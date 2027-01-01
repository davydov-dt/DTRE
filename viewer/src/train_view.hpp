// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#ifdef OPENRTS_HAS_WGPU
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <set>
#include <span>
#include <memory>
#include <cstdint>
#include <tuple>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <openrts/audio/audio_engine.hpp>
#include <openrts/audio/interior_acoustics.hpp>
#include <openrts/simulation/alsn.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/net/placement.hpp>
#include <openrts/audio/sound_bank.hpp>
#include <openrts/audio/sound_instance.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/mods/train_spawn.hpp>
#include <openrts/simulation/joint_items.hpp>
#include <openrts/simulation/train_run.hpp>
#include <openrts/simulation/cargo.hpp>
#include <openrts/simulation/electronic_map.hpp>
#include <openrts/simulation/milepost.hpp>
#include <openrts/simulation/signal_reading.hpp>
#include <openrts/simulation/stock_rules.hpp>
#include <openrts/simulation/track_profile.hpp>
#include <openrts/formats/activity.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/train_path.hpp>
#include <openrts/renderer/lightning.hpp>
#include <openrts/renderer/snow_wind.hpp>
#include <openrts/renderer/frustum.hpp>
#include <openrts/renderer/model_assets.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/wide_lines.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/screen_quads.hpp>
#include <openrts/renderer/glow_sprites.hpp>
#include <openrts/renderer/side_mirrors.hpp>
#include <openrts/renderer/route_streamer.hpp>
#include <openrts/renderer/light_shafts.hpp>
#include <openrts/renderer/scene_effects.hpp>
#include <openrts/assets/height_field.hpp>
#include <openrts/formats/terrain.hpp>
#include <openrts/simulation/auto_driver.hpp>
#include <openrts/simulation/dispatcher.hpp>
#include <openrts/simulation/electrification.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/speed_limits.hpp>
#include <openrts/simulation/tape.hpp>
#include <openrts/simulation/cassette_recorder.hpp>
#include <openrts/simulation/timetable.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/simulation/train_lights.hpp>
#include <openrts/simulation/train_route.hpp>
#include <openrts/simulation/traffic.hpp>
#include <openrts/trainplugin/native_plugin.hpp>

#include "air_inspector.hpp"
#include "brake_settings_ui.hpp"
#include "camera.hpp"
#include "cab_api.hpp"
#include "cab_hands.hpp"
#include "cab_view.hpp"
#include "car_works.hpp"
#include "hand_switches.hpp"
#include "pantograph_arcs.hpp"
#include "train_extra_sounds.hpp"
#include "engineer.hpp"
#include "head_motion.hpp"
#include "legacy_cab.hpp"
#include "particle_effects.hpp"
#include "profile_strip.hpp"
#include "saved_traffic.hpp"
#include "savpe_maker.hpp"
#include "savpe_voice.hpp"
#include <openrts/simulation/savpe_panel.hpp>
#include "viewer_scene.hpp"

namespace openrts::viewer {

class CargoSystem;
class Desks;

class CargoCatalog; // cargo_view.hpp
class TrainDisplays; // train_displays.hpp
struct ActivityAssignment; // activity_view.hpp
struct ActivityCutOrder;
enum class ActivityFailure : std::uint8_t;

// A consist from the content on the route: simulated (simulation::Train on a
// fixed step), driven with the keyboard, drawn with posed bogies and wheels,
// and heard through its cars' sound scripts. Uncoupled cuts stay on the
// track as further trains (not driven); trains that meet couple, push or
// collide as RTS decides (simulation::resolve_contacts).
class TrainView {
public:
    // Who drives a train: the keyboard, the test driver along its path, or
    // nobody (it stands with its brakes as they are).
    // The simulation's (train_run.hpp, docs/car-architecture.md step 5).
    using Role = simulation::TrainRole;
    using TrafficTuning = simulation::TrafficTuning;
    struct Summary {
        std::uint64_t id{};
        std::string name;
        Role role = Role::standing;
        double speed{};      // m/s
        bool placed = false;
        std::size_t cars{};
        double length{};
        float target = -1.0f; // the test driver's target speed, m/s
        bool derailed = false;
        bool asleep = false;  // STATIC: not simulated until something moves it
        bool live = false;    // RTS's PLAYER type: its DLLs run (TrainView::set_live)
    };

    TrainView(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route, formats::RoutePosition origin,
              simulation::TrackNetwork& network);
    ~TrainView();

    // Loads the consist (RTS lookup: CONSISTS_RTS, then CONSISTS; or a
    // virtual path) and its stock; returns an error text on failure.
    [[nodiscard]] std::string load(std::string_view consist);
    // Puts the loaded train with its front at (node, offset).
    [[nodiscard]] std::string place(std::uint32_t node, double offset, bool forward);
    // Puts the train on a route path as explore mode does: the rear at the
    // path start, the train along the path's first leg.
    [[nodiscard]] std::string place_on_path(const formats::TrainPath& path);
    // A path of the route by file name, id or name (case-insensitive); the
    // first path for an empty name.
    [[nodiscard]] const formats::TrainPath* find_path(std::string_view name) const;
    // Puts the train on this path as soon as its shapes are loaded.
    void select_path(const formats::TrainPath& path);
    // Puts the loaded train on the rails nearest `place`: its front there,
    // moved on where its cars have no room behind it; running the way
    // `heading` looks (radians from north towards east), none: the way with
    // more track ahead.
    [[nodiscard]] std::string place_near(const formats::RoutePosition& place, std::optional<double> heading);
    // Where the train stands once its shapes are loaded: on a path that is
    // none of the route's (the map editor's Play), else by a place.
    struct StartAt {
        std::optional<formats::TrainPath> path;
        formats::RoutePosition place;
        std::optional<double> heading;
    };
    // (No consist loaded: as soon as one is.)
    void request_start(StartAt at);
    // The same on the route's first path; a route with none: by its start.
    void request_start();
    [[nodiscard]] bool loaded() const noexcept;
    [[nodiscard]] bool placed() const noexcept;
    // For the start's loading screen: `settled` once the train is on the
    // track and the start view applied (or it cannot be put on the track);
    // `pending` its shapes still loading, and for a start in the cab
    // (`cab`) the cab.
    struct Loading {
        bool settled = true;
        std::size_t pending = 0;
        bool cab = false;
    };
    [[nodiscard]] Loading loading() const;
    [[nodiscard]] const std::string& consist_name() const noexcept { return consist_; }
    // The engine the player drives: its Name as written (the file's name without one);
    // empty while no train is driven (for the Discord profile).
    [[nodiscard]] std::string driven_name() const;
    // A train by its id for the logs: its name, scenario ID, cars, speed.
    [[nodiscard]] std::string describe_train(std::uint64_t id) const;

    void update(const SceneInput& input, ViewerCamera& camera, float elapsed, renderer::ModelLibrary& library,
                audio::AudioEngine* sound);
    // The trains' cars for this frame. A car out of `frustum` is left out,
    // or given as a shadow caster only (no pose) when it is within
    // `shadow_range` of `eye`; one farther than `draw_distance` (on the
    // ground plane) is left out. The car the engineer is in is always drawn.
    struct SubmitView {
        const renderer::Frustum* frustum = nullptr;
        glm::vec3 eye{};
        float draw_distance = 0.0f;  // <= 0: no limit
        float shadow_range = 0.0f;
        // A side mirror's view, drawn before the frame's own: the cars'
        // outsides alone, the one with this mirror (side_mirrors()) without
        // its mirrors; nothing of the frame's is stepped or kept.
        std::optional<std::uint64_t> mirror;
    };
    void submit(renderer::ModelRenderer& renderer, renderer::ModelLibrary& library) {
        submit(renderer, library, SubmitView{});
    }
    void submit(renderer::ModelRenderer& renderer, renderer::ModelLibrary& library, const SubmitView& view);
    // The side mirrors drawn as mirrors (the setting): from inside the cab,
    // where the car's outside is not drawn, their parts are then.
    void show_side_mirrors(bool on) noexcept { side_mirrors_on_ = on; }
    // The mirrors of the cars drawn last frame within `distance` of `eye`,
    // where they are now; those of the driver's own cab turned for the seat.
    [[nodiscard]] std::vector<renderer::MirrorGlass> side_mirrors(renderer::ModelLibrary& library, const glm::vec3& eye, float distance);
    // The engineer into the driving cab's seat (--capture-cab); with
    // OPENRTS_CAB_LOOK_ADD=<yaw>,<pitch> (radians) his head turned so much.
    void enter_cab();
    // The id of the train put on the track last (OPENRTS_SPAWN_CHECK).
    [[nodiscard]] std::uint64_t last_train_id() const;
    // Where a train `length` m long stands with its rear `gap` m ahead of
    // the player's front (OPENRTS_SPAWN_CHECK=couple:...): its head.
    [[nodiscard]] std::optional<simulation::TrackLocation> ahead_of_player(double length, double gap) const;
    // Where switch `id` of the cab the engineer is in is, in the scene (its
    // .sd Position): for OPENRTS_SPAWN_CHECK's click, a mouse's ray at it.
    [[nodiscard]] std::optional<glm::vec3> cab_switch_point(std::uint32_t id) const;
    // What the last pointer() found under the mouse: the switch's id, or -1.
    [[nodiscard]] std::int64_t hovered_switch() const {
        const auto* cab = engineer_cab();
        if (!hovered_ || !hovered_->control || !cab || hovered_->index >= cab->description().switches.size()) return -1;
        return cab->description().switches[hovered_->index].id;
    }
    // Whether the player's train has a cab to go back into (Ctrl+F).
    [[nodiscard]] bool has_driving_cab() const noexcept { return cab_ != nullptr; }
    // Walking is the player's, not a train's (the main panel's "On foot"):
    // on, he stands on the ground under `eye` and walks, into a cab of his
    // train by its door; off, the free camera.
    void set_walking(bool on, const glm::vec3& eye);
    [[nodiscard]] bool walking() const noexcept { return engineer_.active(); }
    // The engineer up from the chair (walking() is also true seated at the
    // desk: openRTS's cab is the engineer's chair).
    [[nodiscard]] bool on_foot() const noexcept { return engineer_.on_foot(); }
    [[nodiscard]] bool in_passenger_seat() const noexcept { return engineer_.in_passenger_seat(); }
    // The cab the engineer is in as the last submit() drew it: a sphere
    // around his place in it, fixed to the cab, and its forward, for the
    // cab's own shadow map.
    [[nodiscard]] std::optional<renderer::ShadowFocus> cab_shadow_focus() const { return cab_focus_; }
    // The cab or salon the engineer is in as submit() drew it: its shape's
    // box (the light shafts' dust), while he is in it.
    [[nodiscard]] std::optional<renderer::LightShaftRoom> light_shaft_room() const {
        return viewing_inside() ? cab_room_ : std::nullopt;
    }
    // Raindrops on the glass of the cab or salon he is in (openRTS, the
    // "Raindrops on the glass" setting): `amount` the rain's (0: none),
    // `time` the scene's clock, `since` when it began on it. Each call marks
    // where the wipers are now as wiped at `time`.
    [[nodiscard]] std::optional<renderer::ModelRainGlass> rain_glass(float amount, float time, float since);
    // Every frame: the DLL's cab window and what Enter does where he stands.
    void draw_overlay();
    // The panel's Train tab: the buttons and switches on top, what the train
    // is doing below.
    void draw_panel();
    // The brakes' settings from the Esc menu (game_menu.hpp), as the Train
    // tab's section takes them.
    void take_brake_settings(const BrakeSettings& settings);
    // The 3-D cab and the engineer on foot (the Train tab and the DLL's cab window).
    void draw_cab_controls();
    void set_origin(const formats::RoutePosition& origin);
    // The streamed world objects near the camera: obstacles for derailed
    // cars sliding along (null: none).
    void set_obstacles(const std::vector<renderer::StreamedInstance>* obstacles) { obstacles_ = obstacles; }
    void stop_sound(audio::AudioEngine& sound);
    // The player's cab keys are on (a locomotive DLL's cab): the viewer's
    // camera and default driving keys are off.
    [[nodiscard]] bool keyboard_captured() const noexcept;
    // A cab control in the mouse's hand (a handle or a blind dragged, RTS
    // 0x4121BC): the helper's, else the engineer's.
    [[nodiscard]] bool control_in_hand() const noexcept;
    // Brakes.dll's springs of the brake handles with openRTS's devices.
    void spring_brake_handles();
    std::map<std::int32_t, double> spring_asked_; // a spring's switch -> when it was set back (step time)
    bool mouse_down_ = false; // the left button down, as the pointer last saw it
    // Standing in a cab, outside or on a car (not in a chair).
    [[nodiscard]] bool engineer_on_foot() const noexcept { return engineer_.on_foot(); }
    // On foot with something for Enter where he stands (the prompt shown
    // offers it; not with the car menu open): E does it, else E opens the
    // car menu (key_layout.hpp).
    [[nodiscard]] bool engineer_action_at_hand() const;
    // On foot outside: collide with the world's objects or only with the
    // ground and the trains (the Train window's checkbox; Num/ or Shift+=).
    void toggle_walk_objects();
    // The note in the screen's centre for some seconds.
    void show_note(const std::string& text, double seconds = 3.0);
    // While he is in a DLL train's driving cab another cab of it drives
    // (its DLL kept that one master): what to do, else empty.
    [[nodiscard]] std::string cab_not_driving() const;
    std::string cab_not_driving_logged_; // the line last put in the log (once each time it comes up)
    // A world object's collision (its world tile and UiD): off, the engineer
    // walks through it and a sliding car passes it (the inspector; for this
    // session).
    [[nodiscard]] bool object_collides(std::int32_t tile_x, std::int32_t tile_z, std::uint32_t uid) const {
        return !collision_off_.contains({tile_x, tile_z, uid});
    }
    void set_object_collides(std::int32_t tile_x, std::int32_t tile_z, std::uint32_t uid, bool collides);
    // Whether the driving keys (the DLL's cab keys, openRTS's handles) reach
    // the driven cab: not while the engineer is on foot out of the driven car
    // (on the platform, in another car). With the engineer off (an outside
    // camera) they do, as RTS lets one drive from any view.
    [[nodiscard]] bool cab_keys_live() const noexcept;
    // The player's cab's keys (AssignKey texts) and what each works (its
    // hint, else its name): a script mod's key on one of them is not run
    // (mod_ui.cpp, game_keys.hpp).
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> cab_assigned_keys() const;
    // Which of a sound script's camera groups play for the player's train.
    [[nodiscard]] audio::SoundCamera sound_camera() const noexcept;
    // How fast the camera moves, m/s of game time, scene (the listener's
    // Doppler): the car it rides with — his car in the cab or a salon, the
    // car view's (F3), the head of the train followed — else standing (a
    // free camera, a man on the ground; testers 2026-12-19).
    [[nodiscard]] glm::vec3 listener_velocity() const;
    // The share of a sound outside that reaches the engineer's room through
    // its doors and windows (1 when he is in no room). RTS multiplies every
    // sound object by it: trains, the world, the weather (0x44AB7C,
    // docs/sound.md "Rooms and sound proofing").
    [[nodiscard]] float outside_gain() const noexcept { return outside_gain_; }
    [[nodiscard]] bool following() const noexcept { return follow_; }
    void stop_following() noexcept { follow_ = false; }
    // A network player with no train of his own: the camera put once
    // behind the first train, then free (not following a train that is not
    // his; testers 2026-11-21).
    void look_once_then_free() noexcept {
        follow_ = true;
        free_after_look_ = true;
    }
    // Terrain height at a scene point (x, z), when its tile has heights.
    [[nodiscard]] std::optional<float> ground_at(const glm::vec3& point) const { return ground_height(point); }
    // The ground read again on its next use (the terrain's files changed).
    void forget_ground() const { ground_.reset(); }
    // A tile's ground as the map editor has it (docs/editor.md 3.3: its
    // terrain tools edit it in memory), in place of the route's; none: the
    // route's again. Kept over forget_ground().
    void set_ground_tile(std::int32_t tile_x, std::int32_t tile_z, std::shared_ptr<const assets::HeightGrid> grid) const;
    // The driven train.
    [[nodiscard]] const simulation::Train* train() const noexcept;
    // Train `id` is the one driven from the keyboard (the player's).
    [[nodiscard]] bool is_player(std::uint64_t id) const noexcept;
    // Every train on the track (the driven one first).
    [[nodiscard]] std::vector<const simulation::Train*> trains() const;
    // The shapes (core::VirtualPath::key()) the trains use now: their cabs'
    // and those of the cars within train_keep_range; the world's models let
    // go (RouteStreamer::take_released_models) keep these.
    [[nodiscard]] std::unordered_set<std::string> shapes_in_use() const;
    // Whether something else keeps a shape the trains no longer need (the
    // route's, for a static car in the world): left in the library then.
    void set_shape_keeper(std::function<bool(const std::string&)> keeper) { shape_keeper_ = std::move(keeper); }
    // The diesel exhausts of the trains this frame (SmokeView) and their
    // smouldering wooden shoes: those of the cars drawn, within
    // `draw_distance` of `eye` along the ground (0: every one).
    void collect_exhausts(std::vector<ExhaustSource>& out, const glm::vec3& eye, float draw_distance) const;
    // The lying snow blown up from under the bogies of running cars
    // (openRTS): `cover` the snow lying (0..1), `level` 1 little, 2 normal;
    // cars beyond `reach` metres from `eye` none (the frame rate).
    void collect_snow_dust(std::vector<ExhaustSource>& out, float cover, int level, const glm::vec3& eye) const;
    // The same with the air round the eye (renderer::snow_wind_volume): each
    // bogie of a running car, and the leading car's front ploughing the snow
    // aside, as the GPU's grains take them; the nearest to `eye` first.
    void snow_dust_emitters(std::vector<renderer::SnowDustEmitter>& out, float cover, int level, const glm::vec3& eye) const;
    // A traveller at the end of the train that leads (by the motion, else
    // the reverser), facing away from the train.
    [[nodiscard]] std::optional<simulation::TrackTraveller> ahead() const;
    [[nodiscard]] glm::vec3 head_position() const;
    // RTS's config.ini (engineer.Height, engineer.velocity, ...): it is not in the VFS.
    void set_rts_config(std::string text);
    // The installation (MODS_OPENRTS, openrts.ini): the car menu keeps a
    // car type's distributor in a mod there.
    void set_install_root(std::filesystem::path root) { install_root_ = std::move(root); }
    // The air is always the realistic one; --realistic-air is kept for
    // older scripts and does nothing.
    void set_realistic_air(bool on) noexcept { (void)on; }
    // The brakes' preset of the start menu (brake_settings_ui.hpp): the
    // fields a train made after this starts with; the Train window's own
    // settings then go from there.
    void set_brake_settings(const BrakeSettings& settings);
    // --physical-air: the pneumatics of parts (docs/pneumatics.md) for this
    // run, over the remembered choice; nothing is remembered.
    void set_physical_air_run() noexcept {
        physical_air_run_ = true;
        physical_air_ = true;
    }
    // --no-derail: no train of this run comes off the rails, over the
    // remembered choice (the panel's own does not turn it on again); nothing
    // is remembered. Not in a network game (its server decides).
    void set_no_derail_run() noexcept {
        no_derail_run_ = true;
        derailment_ = false;
        derailment_loaded_ = true;
    }
    // Switch `id` of the player's cab to `state` (--capture-switch).
    // 100000 + n: the cab's InteriorWindow n opened (state 1) or shut, as by
    // hand (not while its DLL keeps it as it is).
    void set_cab_switch(std::uint32_t id, std::uint32_t state) {
        if (id >= 100000u) {
            const std::size_t window = id - 100000u;
            if (cab_ && window < cab_->description().windows.size() && !cab_->window_locked(window) &&
                cab_->window_wanted(window) != (state != 0))
                cab_->toggle_window(window);
            return;
        }
        if (legacy_) legacy_->set_switch(id, state);
        if (native_) (void)native_->operate(static_cast<OrtsHandle>(id), static_cast<float>(state));
    }
    [[nodiscard]] std::optional<std::pair<std::uint32_t, std::uint32_t>> cab_switch_state(std::uint32_t id) const {
        const auto* out = native_ ? &native_output_ : legacy_ ? legacy_->output(legacy_->player()) : nullptr;
        if (!out || id >= out->switches.size()) return std::nullopt;
        return std::pair{out->switches[id].state, out->switches[id].set_state};
    }
    // The player's own control desk (desks.hpp): its controls kept where its
    // handles stand, each update, while there is something to do; null: none.
    void set_desks(Desks* desks) noexcept { desks_ = desks; }
    // The cab the desk works now, as the last update left it (null: none).
    [[nodiscard]] CabHands* cab_hands() const noexcept { return hands_.get(); }
    // That cab's instruments, for the player's other programs (cab_api.hpp).
    [[nodiscard]] CabPanel cab_panel() const;
    // Car `car` of the driven train: shape space to world (no body sway).
    [[nodiscard]] std::optional<glm::mat4> car_transform(std::size_t car) const;
    // The car the player rides in (in its cab or salon, seated or standing,
    // or on its outside), by its key, and the camera's eye and heading in
    // that car's shape space (x right, y up, z its front; heading about its
    // up axis, 0 its +z) as the last update left them; none on foot, in the
    // outside views. And a place given so in car `key` (any train's) where
    // that car is drawn this frame, on the route. For the network's players
    // riding in trains (testers 2026-12-21: placed by their world place 4
    // times a second, they jumped about in a moving train).
    struct CarPlace {
        std::uint32_t key{};
        glm::vec3 at{0.0f};
        float heading{};
    };
    [[nodiscard]] std::optional<CarPlace> camera_in_car() const;
    [[nodiscard]] std::optional<formats::RoutePosition> place_in_car(std::uint32_t key, const glm::vec3& at) const;
    // The player's own figure as the network's other players see it
    // (v2::PlayerBody): the engineer seated, standing or walking, wherever
    // the camera looks from (F3's views of the train keep him at the desk).
    // None in the free camera: there is no engineer then.
    struct BodyPlace {
        bool seated = false;
        std::uint32_t key{};          // the car he is in or on; 0 on the ground
        glm::vec3 at{0.0f};           // in that car's shape space: the seat, or what is under the feet
        formats::RoutePosition ground; // on the ground: what is under the feet
        float heading{};              // where he faces there, 0 +z
    };
    [[nodiscard]] std::optional<BodyPlace> engineer_body() const;
    // Car `key` (any train's) as this frame draws it, its shape's space to
    // the scene: swaying on its springs, but the car whose inside the
    // camera is in (its cab is drawn at rest, RTS 0x424488).
    [[nodiscard]] std::optional<glm::mat4> drawn_car(std::uint32_t key) const;

    // The trains' displays drawn by RmlUi (docs/train-displays.md): the
    // scene's, null without them; the game's time of day they show.
    void set_displays(TrainDisplays* displays) noexcept { displays_ = displays; }
    void set_display_clock(const double time_of_day) noexcept { display_clock_ = time_of_day; }

    // The game's time so many times as fast (Ctrl++, RTS's 0x550DF4): that
    // many times the frame's steps are run in each update, as many as fit
    // into pace_budget. time_ahead(): the seconds run in the last update
    // beyond the frame's; ran(): there was a train to run.
    void set_pace(const int pace) noexcept { pace_ = (std::max)(pace, 1); }
    [[nodiscard]] double time_ahead() const noexcept { return time_ahead_; }
    [[nodiscard]] bool ran() const noexcept { return ran_; }

    // Track control (docs/paths.md): every train, paths, roles.
    [[nodiscard]] std::vector<Summary> summaries() const;
    // By car of train `id`: a locomotive (the map marks them); empty: no such train.
    [[nodiscard]] std::vector<bool> engine_cars(std::uint64_t id) const;
    // A train's cars for the inspector: what they are and where drawn.
    struct InspectedCar {
        std::size_t index{};
        std::string name;    // the definition's Name
        std::string file;    // TRAINS/TRAINSET/<folder>/<file>.eng or .wag
        core::VirtualPath shape;
        bool engine = false;
        float mass{}, length{}, width{}, height{};
        std::string library; // the .eng's LibraryModule
        std::optional<glm::mat4> transform; // shape space to the scene, when drawn
    };
    [[nodiscard]] std::vector<InspectedCar> inspected_cars(std::uint64_t train) const;
    // The inspector's lamp editor (F12): the lights of a car's type, changed
    // in place (every car of that type, at once, paused too); nullptr for no
    // such car.
    [[nodiscard]] std::vector<formats::LightDefinition>* car_lights(std::uint64_t train, std::size_t car);
    // Kept in the edits mod's companion (<file>.eng.openrts / .wag.openrts):
    // what was done, for the inspector.
    [[nodiscard]] std::string save_car_lights(std::uint64_t train, std::size_t car, const std::string& mod);
    // Back to the files' (the companion's in effect, if any).
    void revert_car_lights(std::uint64_t train, std::size_t car);
    // Light `light` of that car's type held on in its State `state` (to set
    // it by day, standing); none: as the rules say.
    void hold_car_light(std::uint64_t train, std::size_t car, std::optional<std::pair<std::size_t, std::size_t>> light);
    // Where light `light` of the car is (its State `state`): the light's own
    // space to the scene (+Z the way it shines), as update_lights places it.
    [[nodiscard]] std::optional<glm::mat4> car_light_place(std::uint64_t train, std::size_t car, std::size_t light, std::size_t state) const;
    [[nodiscard]] const simulation::Train* train_by_id(std::uint64_t id) const;
    [[nodiscard]] simulation::Dispatcher& dispatcher() noexcept { return *dispatcher_; }
    [[nodiscard]] const simulation::Dispatcher& dispatcher() const noexcept { return *dispatcher_; }
    [[nodiscard]] const simulation::SpeedLimits& speed_limits() const noexcept { return *limits_; }
    // The DLLs' start state for the next loaded consist: -1 running (the
    // default), 0 cold, 1 on (an activity's TrainState, docs/train-dll.md).
    void set_start_state(int state) noexcept { start_state_ = state; }
    // The next loaded consist on chocks under its first and last wheels
    // when it puts none of its own (PlaceDrag): it does not roll off down a
    // grade before the brakes are charged (the menu's choice, --chocks).
    void set_start_chocks(bool on) noexcept { start_chocks_ = on; }
    // The state train `id` starts its DLLs in (0 cold, 1 on, -1 running):
    // the network's, as the server keeps it, whichever way the player gets
    // into it (testers 2026-11-21: a cold ВЛ80Т given to a player already
    // in the world started running).
    void set_unit_start_state(std::uint64_t id, int state);
    // Where the player starts once the driven train stands on the track
    // (--spawn): in its cab; on foot beside the cab car, as RTS starts an
    // activity by default (0x42F4A4: 2 m off the car's left side at its
    // front end); or the free camera above the train.
    // `position`: a scenario's start outside the trains (start_activity).
    enum class StartView : std::uint8_t { none, cab, car, above, position };
    void set_start_view(StartView view) noexcept {
        start_view_ = view;
        starts_in_cab_ = view == StartView::cab;
    }
    // An RTS scenario (formats::Activity, docs/activities.md), at the next
    // update: its own consists and paths (RTS_ACT/<name>, `folder`) found
    // before the route's and RTS's; the player's service's train driven, at
    // its path's start; the standing (STATIC) services' trains where their
    // placement says; a train whose stock is missing left out (the log
    // says which car); the player where the header says. The trains there
    // now go. The player's train gets its service's path (the dispatcher
    // reserves it, block points hold it); the traffic services' trains start
    // at their times and run as RTS's traffic (docs/traffic.md).
    void request_activity(std::shared_ptr<const formats::Activity> activity, core::VirtualPath folder) {
        pending_activity_ = std::move(activity);
        pending_activity_folder_ = std::move(folder);
    }
    // The scenario's trains have been put on the track (or tried to).
    [[nodiscard]] bool activity_started() const noexcept { return activity_started_; }
    // A scenario's train by its service and number in it (TrainID ( s t )):
    // the player in its cab; some car of it within `radius` m of `at` on the
    // ground; a car's value for WagonState (from 0: BrakeCylinder,
    // BrakePipe in kgf/cm2, Speed in km/h); the couplings of the scenario's
    // trains since the last call (the two ids; a coupled train keeps the
    // earlier one's, the player's); a train given another id (AssignService).
    using ActivityId = std::pair<std::uint32_t, std::uint32_t>;
    [[nodiscard]] bool activity_in_cab(ActivityId train) const;
    // `reach`: WAGON_ANY (any car; also ""), WAGON_ALL (the first and the
    // last one), WAGON_FRONT, WAGON_BACK, WAGON_NUM n (from 0, negative from
    // the tail), WAGON_PLAYER and PLAYER (the player's car).
    [[nodiscard]] bool activity_near(ActivityId train, const formats::RoutePosition& at, double radius, std::string_view reach) const;
    // A car by its place in the train (negative from the tail) or by its
    // scenario ID (`by_id`: the train it started in and its consist UiD):
    // the state variable `name` of activity_WagonStateVariables (BrakeCylinder,
    // Auxiliary, PipePressure, MainReservoir, IndependentBrake, Handbrake,
    // Velocity, Acceleration in kgf/cm2, %, m/s; SMSStream of its CABIN or
    // WAGON sound; Panto, LocoState and CABIN Switch from its DLL;
    // PlayerInArea, PlayerInChair).
    [[nodiscard]] std::optional<double> activity_car_value(ActivityId train, std::int32_t number, bool by_id, std::string_view area,
                                                           std::string_view name, int idx, int sub) const;
    // ReachReversePoint: the reverse points of its path the train has
    // reached (the legs it finished); nullopt without a path.
    [[nodiscard]] std::optional<std::size_t> activity_reverse_points(ActivityId train) const;
    // SendSoundTrigger: the scenario's sound object `object`, or (-1) the
    // sounds of car `number` of `train`.
    void activity_sound_trigger(std::int32_t object, std::uint32_t code, ActivityId train, std::int32_t number);
    // ModifyWagons: a WagonGroup on a scenario's train (apply_wagon_group).
    void activity_modify_wagons(ActivityId train, const formats::ActivityWagonGroup& group);
    [[nodiscard]] std::vector<std::pair<ActivityId, ActivityId>> take_activity_couplings() {
        return std::exchange(activity_couplings_, {});
    }
    // A train given over to a service (AssignService): its id, its kind (the
    // driven one keeps the player), its path where `how` says so.
    void retag_activity(ActivityId from, ActivityId to, const ActivityAssignment& how);
    // The scenario's train the player drives; its Train's id (none on the track: nullopt).
    [[nodiscard]] std::optional<ActivityId> activity_player_train() const;
    [[nodiscard]] std::optional<std::uint64_t> activity_train_id(ActivityId train) const;
    // ReachEndPoint: m from its head to its path's end (0: it stands there).
    [[nodiscard]] std::optional<double> activity_to_path_end(ActivityId train) const;
    // StopAtStation, DepartFromStation: the boarding at stop `station` (from
    // 0, -1 any) of the driven train's timetable begun, or over (`left`).
    [[nodiscard]] bool activity_station(ActivityId train, std::int32_t station, bool left) const;
    // RemoveTrain: gone as at its remove time (update_traffic).
    void activity_remove_train(ActivityId train);
    // UncoupleCars; false: no such cars.
    bool activity_uncouple(const ActivityCutOrder& order);
    // ApplyEmergencyBrake: the emergency valve of car `car` of a player's
    // train open for `time` s; not positive: every one shut.
    void activity_emergency_brake(ActivityId train, std::int32_t car, double time);
    // What the driven train did since the last call that FailActivityOn...
    // may forbid (the signals passed come from the SignalView).
    [[nodiscard]] std::vector<ActivityFailure> take_activity_failures();
    // Traffic (docs/traffic.md): the scenario's traffic trains that started
    // since the last call; its block points released or enabled (service 0
    // the global ones, point -1 all of them); ModifyVelocity (not positive:
    // unchanged); WaitHere (not positive: for good).
    [[nodiscard]] std::vector<ActivityId> take_activity_started() { return std::exchange(traffic_started_, {}); }
    void activity_block_point(std::uint32_t service, std::int32_t point, bool enabled, double distance);
    void activity_modify_velocity(ActivityId train, float speed, float acceleration, float deceleration);
    void activity_wait_here(ActivityId train, double time);
    // Start / StopIgnoringSignals, Start / StopIgnoringSpeedLimits (nothing:
    // unchanged).
    void activity_ignore(ActivityId train, std::optional<bool> signals, std::optional<bool> speed_limits);
    // The cars of a scenario's train now (0: none in play).
    [[nodiscard]] std::size_t activity_car_count(ActivityId train) const;
    // UncoupleCars: a scenario's train cut in two since the last call: the
    // id it had, its head and tail parts' cars, the cut's cars (the train
    // they started in, their UiDs).
    struct ActivityCut {
        ActivityId train{};
        std::size_t head{}, tail{};
        std::vector<std::pair<ActivityId, std::uint32_t>> cut;
        std::optional<ActivityId> cut_id; // the id the cut has now
    };
    [[nodiscard]] std::vector<ActivityCut> take_activity_cuts() { return std::exchange(activity_cuts_, {}); }
    // SetDefaultUncouple: a cut from `train` becomes `new_id` (standing:
    // NewType STATIC); the part with `main` (its starting train, UiD) keeps
    // the train's id.
    struct UncoupleRule {
        std::optional<ActivityId> new_id;
        bool standing = false;
        std::optional<std::pair<ActivityId, std::uint32_t>> main;
    };
    void activity_default_uncouple(ActivityId train, UncoupleRule rule) { uncouple_rules_[train] = std::move(rule); }
    // ChangeServiceStartupType: the service's trains not started yet wait
    // (NONE, `starts` false) or start at their times.
    // SpawnTrain: that train, not on the track yet, is put there now.
    void activity_spawn_train(std::uint32_t service, std::uint32_t train);
    void activity_service_startup(std::uint32_t service, bool starts);
    // SetSpeedLimit: the train's limit, m/s (not positive: none); the
    // driven train's DLL and the speed panel see it, traffic keeps under it.
    void activity_speed_limit(ActivityId train, float limit);
    // Situations: the trains on the route as they stand (roles, where each
    // front is, the cars in order), <situation_folder>/<name>.situation.
    [[nodiscard]] std::filesystem::path situation_folder() const;
    [[nodiscard]] std::vector<std::string> situations() const;
    [[nodiscard]] std::string save_situation(const std::string& name) const;
    // A saved game (docs/saves.md): the trains as a situation keeps them,
    // each one's running state (Train::save_state), its DLLs' (by car key),
    // its path and place on it, a scenario train's service, and whether the
    // engineer was in the cab. Text for the save file's [trains] part.
    [[nodiscard]] std::string save_game() const;
    // Puts a save_game() text back: the trains at the next update, their
    // state once their shapes are fitted, the DLLs' once the host has them.
    // An error, or empty. `none_allowed` (the map editor's Stop): a save
    // with no trains takes off the ones put on since.
    [[nodiscard]] std::string load_game(const std::string& text, bool none_allowed = false);
    // One train's own state for the network (2026-11-21): its cars' air,
    // switches and flags (Train::save_state) and, when its DLLs run here,
    // theirs by car index; put back into the train when it is the player's
    // again (the DLLs' once they run), but not its place, motion and chocks
    // (the server's are now's; Train::restore_state `place`), nor at all
    // when it is of another number of cars. Empty: no such train of ours.
    [[nodiscard]] std::string own_state(std::uint64_t id);
    void restore_own_state(std::uint64_t id, const std::string& text);
    // A train of ours whose cars came from another computer (a handover):
    // a free end whose coupler the cut there held open closes once no
    // train's end is within 2 m, as a cut here (step_parted). Testers
    // 2026-12-05: the ВЛ10 given back at the double traction's cut only
    // pushed ever after, "автосцепка открыта", as a pusher too.
    void watch_open_ends(std::uint64_t id);
    // The network game's pusher (2026-12-07): our trains' pushes on another
    // computer's trains since the last take (ContactResult::push), by that
    // train: its end pushed at (its car list's front or rear) and N s.
    struct PushOut {
        std::uint64_t train{};
        bool front = false;
        float impulse{};
    };
    [[nodiscard]] std::vector<PushOut> take_pushes() {
        std::vector<PushOut> out;
        for (auto& [_, p] : pushes_) out.push_back(p);
        pushes_.clear();
        return out;
    }
    // Another computer's train pushing one of ours at its front end (its car
    // list's) or rear: the force for the next 0.3 s (Train::set_push).
    void push_train(std::uint64_t id, bool front, float newtons);
    // The player drives from the cab facing the train's rear (its car
    // turned, or its Cabin ( x 1 ) turned in it): the train runs that way
    // for the cab's devices and the dispatcher (RTS train +4 bit 0x40).
    [[nodiscard]] bool driven_from_rear() const;
    // At the rear desk of a cab with a desk at each end (driven_from_rear).
    [[nodiscard]] bool at_rear_desk() const;
    // The way his active cab faces, for the train's head (true: the train's
    // rear; driven_from_rear), 2026-12-20: only while he sits at its desk
    // (or stands where the game put him at it, not having walked off to
    // another cab): walking in or through a cab (the inner one of a
    // two-section engine) changes no head, though its controls are his as
    // RTS makes them. None else; the server then keeps the last one told.
    [[nodiscard]] std::optional<bool> active_cab_rear() const;
    // The car he drives from, 0-based in the driven train (the train's head
    // for the dispatcher, 2026-11-29); SIZE_MAX none.
    [[nodiscard]] std::size_t head_car() const { return driven_car(); }
    // The body of the car the engineer rides in (in its cab or room).
    [[nodiscard]] std::optional<glm::mat4> riding_body() const;
    // Placements (docs/placements.md): trains picked in the free flight - a
    // click picks a train, Ctrl+click adds or drops another, Shift+click
    // drops or takes back one car of a picked train - kept as a set in
    // <placement_folder>/<name>.placement and put beside the trains there,
    // shown first where they will stand.
    [[nodiscard]] bool selecting() const noexcept { return selecting_; }
    // A click at `aim` (the view's -1..1) with the camera at `eye`.
    void select_at(const glm::vec3& eye, const glm::mat4& view_projection, glm::vec2 aim, bool ctrl, bool shift);
    // A click in the free camera on a car: the camera orbits that car.
    void focus_car_at(const glm::vec3& eye, const glm::mat4& view_projection, glm::vec2 aim, ViewerCamera& camera);
    // The picked cars' boxes (yellow) and the preview's (green, red where
    // the track is taken).
    void add_placement_lines(std::vector<renderer::WideLine>& lines) const;
    // A saved game is being put back (its trains not all in their state yet).
    [[nodiscard]] bool loading_game() const noexcept { return !pending_game_.empty() || !pending_dlls_.empty(); }
    // Puts a saved situation back at the next update (the trains there now
    // and their sounds go first).
    void request_situation(std::filesystem::path file) { pending_situation_ = std::move(file); }
    // The Train window's "Load on the path" (OPENRTS_LOAD_CHECK as well).
    void request_load(std::string consist) { pending_load_ = std::move(consist); }
    // A train to put on the track: a situation's, or one from an RTS
    // snapshot (--mp-snapshot): its name, role, where car 0's front stands
    // and its cars front to back.
    struct PlacedTrain {
        std::string name;
        Role role = Role::standing;
        TrafficTuning tuning;
        std::optional<simulation::TrackLocation> front;
        // Without a front: the last car's rear here, the train ahead of it
        // the way `rear` faces (a scenario's placement, a path's start).
        std::optional<simulation::TrackLocation> rear;
        // A scenario's train: its service and its number in it.
        std::optional<std::pair<std::uint32_t, std::uint32_t>> activity_id;
        std::vector<formats::ConsistEntry> cars;
        // The cars' keys (0 or none: new ones). A car keeps its key through
        // couplings and cuts, and the DLL host its DLL by it: a car that
        // comes back finds its DLL as it left it (RTS binds a DLL to its car
        // once, 0x5026FC).
        std::vector<std::uint32_t> keys;
        // A network game's train: each car's width, height, length (m) and
        // mass (kg) as the server gives them. A car whose files are not here
        // is put in as a stand-in of that size, drawn as a dark box (testers
        // 2026-12-05: the ДСП saw no train whose locomotive he lacked).
        // Empty: such a train is not made.
        std::vector<std::array<float, 4>> stand_ins;
    };
    // A new car's key: its CarId in this view's world (car_registry_; never
    // given out before in it).
    [[nodiscard]] std::uint32_t new_car_key() const;
    // The car of a server uid in this world (a network game): the same key
    // when the client connects again and finds the car it has; `taken`, the
    // keys other cars of the game hold now (a uid is not unique).
    [[nodiscard]] std::uint32_t car_for_server_uid(std::uint32_t uid, const std::set<std::uint32_t>& taken) const;
    // Cars gone for good (a train deleted): their keys retired, never given
    // again; what this view kept by them (cabs, the car view) let go.
    void release_cars(const std::vector<std::uint32_t>& keys);
    [[nodiscard]] const simulation::CarRegistry& car_registry() const noexcept { return car_registry_; }
    // Puts these trains back at the next update, as a situation does;
    // `source` names them in the messages.
    void request_trains(std::vector<PlacedTrain> trains, std::string source) {
        pending_trains_ = std::move(trains);
        pending_trains_source_ = std::move(source);
    }
    // A train another client drives (the network, docs/net.md): put on the
    // track now, never simulated and never woken; the network moves it
    // (find_train()->shift / place). Its id, 0 when it does not fit.
    std::uint64_t add_remote(const PlacedTrain& train, std::string* error = nullptr);
    // One of this client's own trains beside the ones there (the network: a
    // second train of the player, one assigned or put back during play):
    // simulated, standing until driven (set_role). Its id, 0 when it does
    // not fit.
    std::uint64_t add_local(const PlacedTrain& train, std::string* error = nullptr);
    // Takes train `id` off the track, the driven one too: the player is let
    // out where he was (no train, the free camera). False: no such train.
    bool drop(std::uint64_t id);
    // A train of this client becomes another's (the network: taken away,
    // RTS kind 2): drawn by the network from now, its DLLs bound but not run
    // (RTS 0x424488); the player leaves it if he drove it. take_back: ours
    // again, its DLLs going on where they stopped.
    bool give_away(std::uint64_t id);
    bool take_back(std::uint64_t id);
    // Couplings and cuts since the last call, for the network (0x460F,
    // 0x460E). A coupling: `survivor` took `absorbed` in, its cars in front
    // or behind, turned or not. A cut: train `from` was cut before car
    // `index`; `kept` holds the part the player stays with (it may be a new
    // train object), `part` the other; `front_part`: the part is the cars
    // before `index`.
    struct Coupling {
        std::uint64_t survivor{}, absorbed{};
        bool absorbed_ahead = false, absorbed_turned = false;
    };
    struct Cut {
        std::uint64_t from{}, kept{}, part{};
        std::size_t index{};
        bool front_part = false;
    };
    [[nodiscard]] std::vector<Coupling> take_couplings() { return std::exchange(couplings_, {}); }
    [[nodiscard]] std::vector<Cut> take_cuts() { return std::exchange(cuts_, {}); }
    // Junctions the engineer threw by hand in a network game since the last
    // call (node, branch): the server decides (0x460A).
    // A network game with owners (docs/train-owners.md, stage 2): another's
    // train boarded at a door (Enter): its car, and whether its passenger
    // doors stood open there; the session asks the server.
    struct GuestAsk {
        std::uint64_t train{};
        std::size_t car{};
        bool doors_open = false;
    };
    [[nodiscard]] std::vector<GuestAsk> take_guest_asks() { return std::exchange(guest_asks_, {}); }
    void set_guest_boarding(const bool on) noexcept { guest_boarding_ = on; }
    // A network game's trains others run (another player's, the server's
    // traffic): pickups here leave them alone, but the one we are aboard
    // (cargo_cars; 2026-12-12: a hopper left on here loaded another
    // player's train under it, and its window showed his car).
    void set_others_trains(std::set<std::uint64_t> ids) { others_trains_ = std::move(ids); }
    // A guest's hands: with the "controls" right they work the cab.
    void set_guest_hands(const bool on) noexcept { guest_hands_ = on; }
    [[nodiscard]] std::vector<std::pair<std::uint32_t, std::uint32_t>> take_junction_throws() {
        return std::exchange(junction_throws_, {});
    }
    // Trains the player may take (the network: his own). On foot, Enter at
    // an exterior door of one of their cabs makes it the driven train; the
    // Train panel lists them with "Drive".
    // A network game (--mp-connect): the panel leaves out what puts trains
    // on the track (paths, consists, situations).
    void set_network(bool on) noexcept { network_game_ = on; }
    // A network game whose server alone couples and cuts (protocol v2
    // revision 2, step 3 of docs/net-protocol-v2.md): a coupling met or
    // asked from the car menu and a player's cut are asked of the server
    // (take_coupling_asks / take_cut_asks), not made here; this game makes
    // them when the server tells it (join_trains, cut_train). A broken
    // coupler still cuts here (its train's physics are this game's).
    void set_structure_by_server(bool on) noexcept { structure_by_server_ = on; }
    [[nodiscard]] bool structure_by_server() const noexcept { return network_game_ && structure_by_server_; }
    // By the trains' object ids (NetSession names them by the server's).
    struct CouplingAsk {
        std::uint64_t train{}, other{}; // ours, the one it met
        bool front = false, other_front = false;
    };
    struct CutAsk {
        std::uint64_t train{};
        std::size_t index{};    // before this car
        bool front_part = false; // the part that leaves: the cars before the cut (the driver stays behind it)
        bool close_cocks = false, keep_open = false;
    };
    [[nodiscard]] std::vector<CouplingAsk> take_coupling_asks() { return std::exchange(coupling_asks_, {}); }
    [[nodiscard]] std::vector<CutAsk> take_cut_asks() { return std::exchange(cut_asks_, {}); }
    // The dispatcher's placements of the network game (net/placement.hpp):
    // the single player's folder, one file format for both (a player's
    // placement sent to the organiser is put there and seen by both).
    [[nodiscard]] std::filesystem::path network_placement_folder() const { return placement_folder(); }
    // Where a network game's own trains' states are kept on this computer
    // (user_data_directory()/train_states/<route>).
    [[nodiscard]] std::filesystem::path train_states_folder() const;
    // The dispatcher's console (2026-11-21, the organiser): the camera does
    // not follow a train put on the track (with none of its own the first
    // one was followed: the dispatcher was taken to each train he put), and
    // no car view (F3).
    void set_console(bool on) noexcept {
        console_ = on;
        if (on) follow_ = false;
    }
    [[nodiscard]] bool console() const noexcept { return console_; }
    // On foot or flying, asked for from a panel (the scene does it as Ctrl+F).
    void ask_walk_toggle() noexcept { walk_toggle_asked_ = true; }
    [[nodiscard]] bool take_walk_toggle() noexcept { return std::exchange(walk_toggle_asked_, false); }
    // A train's category for speed posts as the server says (network).
    void set_category(std::uint64_t id, simulation::TrainCategory category);
    void set_boardable(std::uint64_t id, bool on) {
        if (on) {
            boardable_.insert(id);
        } else {
            boardable_.erase(id);
        }
    }
    // Train `id` becomes the driven one, its cab that of `car` (the engine
    // he walked up to; SIZE_MAX the DLL's own). `seat`: the player is put in
    // its chair (the reserve "Drive"); else he stays where he stands, to
    // get in by the door as into any cab of his. An error, or empty.
    [[nodiscard]] std::string board(std::uint64_t id, std::size_t car = SIZE_MAX, bool seat = true);
    [[nodiscard]] simulation::Train* find_train(std::uint64_t id);
    // Another computer's train put where it is drawn this frame
    // (NetSession::move_trains): drawn there, not between the last two
    // steps' places. The steps' places held where the frames before them
    // had put it, frames and steps out of step: its speed seemed to jump
    // the more the lower the frame rate (2026-12-19).
    void show_remote_now(std::uint64_t id);
    // The time of the trains' last step: steps x simulation::train_step since
    // the view began (the network's fast positions are timed by it: exactly
    // as far apart as the steps that moved the train).
    [[nodiscard]] double step_time() const noexcept { return static_cast<double>(steps_) * simulation::train_step; }
    bool remove_train(std::uint64_t id);
    // A remote train's look as its owner sends it (car_light, car_state):
    // RTS draws another player's train only by these, its own lights'
    // conditions and pantograph rules are not worked out (0x4F07D4).
    void set_remote_light(std::uint64_t id, std::size_t car, std::size_t light, bool on);
    // A car as its owner shows it, as a whole (openrts_car_view,
    // 2026-11-29): every light set, the ones out too; on a whole (`whole`),
    // its sound's streams set right where the owner's stood the same since
    // the whole before and differ here (a release missed: the horn on for
    // ever), not on a change: a trigger on its way would be cut.
    void set_remote_view(std::uint64_t id, std::size_t car, const std::vector<std::uint8_t>& lights,
                         const std::vector<std::uint16_t>& streams, bool whole);
    // A remote car's brake pipe ends (hoses, cocks, cables) as its owner has
    // them (0x45E8 since 0.53.1).
    void set_remote_pipe_ends(std::uint64_t id, std::size_t car, std::uint8_t ends);
    // A train's cars as its owner's simulation has them (0x45E5), for his
    // helpers' F5: ours to send, the helped train's as he sent them.
    struct ShownCar {
        std::uint8_t pipe_ends{}, chocks{}, valves{}, handbrake{}; // handbrake: percent
        float pipe{}, auxiliary{}, control{}, cylinder{}, independent{}, main_reservoir{}; // atm
        float force{}, brake_force{}, joint{}; // N; joint: the coupler behind the car
    };
    struct ShownCars {
        std::size_t driven = SIZE_MAX; // the car he drives from
        float equalising = -1.0f;      // its УР, atm (below 0: none)
        std::vector<ShownCar> cars;
    };
    [[nodiscard]] std::optional<ShownCars> shown_cars(std::uint64_t id) const;
    void set_shown_cars(std::uint64_t id, ShownCars cars);
    void set_remote_look(std::uint64_t id, std::size_t car, std::uint8_t pantographs, bool running);
    // The passenger doors open, a byte per car (bit n: GlobalID n + 1): ours
    // as drawn (to send), another computer's train's as it says (0x45FC).
    [[nodiscard]] std::vector<std::uint8_t> door_groups(std::uint64_t id) const;
    void set_remote_doors(std::uint64_t id, const std::vector<std::uint8_t>& groups);
    // The doors of the cabs open on the train he is on (his or the one he
    // helps on: units_.front()), by car: to send, and as another sent them.
    // Each door and window as wanted (where it is going), not as its node
    // stands: a door still opening was "shut" to the one it was sent to,
    // who sent that back (testers 2026-11-29: a door opening and shutting
    // by itself with a helper, its animation both ways).
    struct CabDoors {
        std::size_t car{};
        std::vector<std::uint8_t> open;
        std::vector<std::uint8_t> windows; // InteriorWindows, a byte each (1 open)
        const void* cab = nullptr; // the cab's view: made anew, its doors are not a change
    };
    [[nodiscard]] std::vector<CabDoors> cab_doors() const;
    // `windows` null: an older openRTS's package, without them. `sound`:
    // each one it moves sounds (another's hand; not a view made anew).
    void set_cab_doors(std::size_t car, const std::vector<std::uint8_t>& open, const std::vector<std::uint8_t>* windows, bool sound = true);
    // Car menu items done here, for the network (0x45FE), and one done on
    // another computer carried out here.
    struct CarAction {
        std::uint64_t train{};
        std::size_t car{};
        bool coupling = false, front = true;
        int item{};
    };
    [[nodiscard]] std::vector<CarAction> take_car_actions() { return std::exchange(car_actions_, {}); }
    void apply_car_action(const CarAction& action);
    // Another computer's train derailed (0x4636): a flag per car, the rolls
    // (now, at rest) of those that came off; the falling runs on here, as in
    // RTS (testers 2026-11-21: helpers and consoles saw nothing).
    void set_remote_derail(std::uint64_t id, const std::vector<std::uint8_t>& derailed,
                           const std::vector<std::array<float, 3>>& rolls); // car, roll now, roll at rest
    // The train the server gives this client (docs/net.md, "Own train"):
    // put on the track now as the driven train, every train there now gone;
    // its DLLs, cab and keyboard as with --situation. An error, or empty.
    [[nodiscard]] std::string place_driven(PlacedTrain train);
    // A train's look as the network sends it (a train simulated here): per
    // car its kind (0 wagon, 1 electric, 2 diesel), raised pantographs,
    // whether it runs, and each light's wanted state with the State it shows.
    struct LightLook {
        bool on = false;
        const formats::LightState* state = nullptr;
    };
    struct CarLook {
        std::uint8_t kind{};
        std::uint8_t pantographs{};
        bool running = false;
        std::vector<LightLook> lights;
    };
    [[nodiscard]] std::vector<CarLook> look_of(std::uint64_t id) const;
    // A train's derailed cars as the network sends them (0x4636): a flag per
    // car and each derailed car's place, heading and roll. Empty while none is.
    struct CarDerail {
        std::size_t car{};
        glm::vec3 heading{0.0f, 0.0f, 1.0f};
        formats::RoutePosition position;
        float tilt{}, tilt_target{};
        float weight{}; // m * g, N
    };
    struct DerailLook {
        std::vector<std::uint8_t> derailed; // by car
        std::vector<CarDerail> cars;
    };
    [[nodiscard]] DerailLook derail_of(std::uint64_t id) const;
    // A line for the player: on the screen a while (show_note) and in the
    // Train panel's message strip. Until 2026-12-08 the panel's only, unseen
    // in play (testers: Num3 on a pickup said nothing, «Пункт погрузки
    // готов» stayed in the hidden panel).
    void say(std::string text) {
        show_note(text);
        message_ = std::move(text);
    }
    // The tape (simulation/tape.hpp, RTS 0x414B40): Ctrl+Num5 starts it on
    // the locomotive he drives and stops it; Num5 says which one it rolls
    // on. Its files go to RTS_TAPES in user_data_directory().
    void tape_key();
    void tape_which();
    [[nodiscard]] bool tape_rolling() const noexcept { return tape_.recording(); }
    [[nodiscard]] const std::filesystem::path& tape_path() const noexcept { return tape_.path(); }
    // The registration cassette: Ctrl+R inserts it into the driven locomotive
    // and extracts it; KLUB_KASS starts and stops the recording. A locomotive
    // without a cassette switch in its cab has no socket.
    void cassette_key();
    [[nodiscard]] bool cassette_recording() const noexcept;
    [[nodiscard]] const std::filesystem::path& cassette_path() const noexcept { return cassette_path_; }
    // A tape kept by itself (a network game: docs/tape.md, "Handed in for
    // decoding"), each frame: with `on` one starts when he drives an engine
    // and ends when its train has not been his for 10 s; not on an engine
    // whose tape he or its DLL has stopped. One whose train never moved is
    // removed.
    void keep_tape(bool on, double elapsed);
    // The tape rolling ended as if by itself: another may begin at once.
    void finish_tape() { stop_tape(); }
    [[nodiscard]] double tape_way() const noexcept { return tape_way_; } // m, of the one rolling
    struct TapeDone {
        std::filesystem::path file;
        double way{}; // m
        bool by_hand = false; // he stopped it himself
    };
    [[nodiscard]] std::vector<TapeDone> take_tapes_done() { return std::exchange(tapes_done_, {}); }
    // A train's exterior sound for the network (0x4639, 0x463D): per car the
    // discrete triggers it played since the last call (the group's
    // NonDistributableTriggers left out) and its Var1..Var8 and distance
    // travelled. Collected only for the trains given to share_sound.
    struct CarSound {
        std::vector<std::uint32_t> triggers;
        std::array<float, 8> vars{};
        float travelled{};
    };
    void share_sound(std::uint64_t id, bool on) {
        if (on) {
            shared_sound_.insert(id);
        } else {
            shared_sound_.erase(id);
        }
    }
    [[nodiscard]] std::vector<CarSound> take_sound(std::uint64_t id);
    // A remote train's sound as its owner sends it: a discrete trigger, and
    // the variables its sound curves read.
    void remote_sound_trigger(std::uint64_t id, std::size_t car, std::uint32_t code);
    void set_remote_sound(std::uint64_t id, std::size_t car, const std::array<float, 8>& vars);
    // A remote TRAFFIC train the server drives: heard as a traffic train
    // (group 5 or 0), its engines by the seeming throttle (RTS's formula,
    // from its acceleration) and pulling while it speeds up.
    void set_remote_traffic(std::uint64_t id, bool traffic, float throttle, bool pulling);
    // The whole exterior sound of a train simulated here, per car (the
    // answer to state_request 2, 0x463A), and another client's applied.
    struct CarSoundState {
        std::array<float, 8> vars{};
        float travelled{};
        std::vector<audio::SoundInstance::StreamState> streams;
    };
    [[nodiscard]] std::vector<CarSoundState> sound_state_of(std::uint64_t id) const;
    void restore_remote_sound(std::uint64_t id, std::size_t car, const std::vector<std::uint32_t>& current);
    // Saves the situation as `name` once the driven train stands on the
    // track (--save-situation, for scripted checks).
    void save_situation_when_placed(std::string name) { save_when_placed_ = std::move(name); }
    // The route's overhead line (docs/electrification.md).
    [[nodiscard]] simulation::Electrification& electrification() noexcept { return *electrification_; }
    // The player train's exterior lights that are on (DLL-switched): glow
    // sprites (type 0, by texture) and light sources for the shaders
    // (headlights, searchlight), made by update().
    struct LightGlow {
        renderer::GlowSprite sprite;
        core::VirtualPath texture;
    };
    [[nodiscard]] const std::vector<LightGlow>& light_glows() const noexcept { return light_glows_; }
    // The pantographs' arcs' threads this frame (pantograph_arcs.hpp), drawn
    // as lightning's are.
    [[nodiscard]] const std::vector<renderer::LightningStrip>& arc_strips() const noexcept { return arc_strips_; }
    [[nodiscard]] const std::vector<renderer::ModelExtraLight>& light_beams() const noexcept { return light_beams_; }
    // The lamps of the cab or salon the engineer is in that are on.
    [[nodiscard]] const std::vector<renderer::ModelExtraLight>& interior_lights() const noexcept { return interior_lights_; }
    // The open passage doors of the car he is in, as doorways into the cars
    // coupled there (ModelLighting::portals).
    [[nodiscard]] const std::vector<renderer::ModelPortal>& portals() const noexcept { return portals_; }
    // --- A helper (помощник машиниста; docs/net.md, "Players and helpers").
    // The network makes him another player's helper: that player's train
    // (another client's here) is first, the one he is in. He walks and sits
    // in it; its cabs show what the engineer's DLLs show (set_helper_output)
    // and what his hands do there goes to the engineer (take_helper_hands),
    // whose DLLs do it (helper_hand). His own driven train stands meanwhile.
    struct HelperHand {
        enum class Kind : std::uint8_t { operate, drag };
        Kind kind = Kind::operate;
        std::size_t car{};
        std::uint32_t id{}, state{};
        float delta{};
        bool release = false;
    };
    // Empty: done; else why not. `seat`: the car whose cab he takes (a
    // player taken in: the engine he drove), else the engineer's first.
    // `guest`: 0 at its controls (a helper, an owner), 1 a guest (stage 2;
    // at the door of car `seat`, his hands idle), 2 a guest with the controls.
    // `by_server`: the server runs it, he is its engineer (no one's helper).
    [[nodiscard]] std::string help(std::uint64_t id, std::size_t seat = SIZE_MAX, bool owner = false, int guest = 0, bool by_server = false);
    void stop_helping();
    [[nodiscard]] std::uint64_t helping() const noexcept { return helping_; }
    // Car `car`'s cab as the engineer's DLLs showed it; its cab triggers play here.
    void set_helper_output(std::size_t car, dllhost::CarOutput output);
    // The car he is in (its cab is sent to him), SIZE_MAX none.
    [[nodiscard]] std::size_t helper_car() const noexcept;
    // The cab car of the train he is at the controls of (even while he
    // looks from outside or stands in the saloon), SIZE_MAX none.
    [[nodiscard]] std::size_t cab_car() const noexcept { return cab_car_; }
    [[nodiscard]] std::vector<HelperHand> take_helper_hands() { return std::exchange(helper_hands_, {}); }
    // The helper's hand on switch `id` of the cab he is at (tests).
    void helper_set_switch(std::uint32_t id, std::uint32_t state) {
        if (helper_cab_) helper_cab_->set_switch(id, state);
    }
    // His hand steps switch `id` of the cab he is at up or down (+1 / -1),
    // as its keys do (tests).
    void helper_step_switch(std::uint32_t id, int direction) {
        if (helper_cab_) helper_cab_->click(id, direction, false);
    }
    // The round trip to the server, s (0: not known): how long the engineer
    // of a train the server runs sees his hand's switch where he put it
    // before the server's cab is taken again (helper_hold).
    void set_helper_link(float round_trip) noexcept { helper_link_ = round_trip; }
    // The engineer's side: a helper's hand on car `car` of the driven train;
    // what came of it, for the log.
    std::string helper_hand(const HelperHand& hand);
    // The engineer's side: car `car`'s cab for his helpers, the cab
    // triggers its DLL posted since the last call; nothing: no DLL cab there.
    [[nodiscard]] std::optional<dllhost::CarOutput> helper_output(std::size_t car);
    // A helper_output not sent: its triggers go with the next one.
    void helper_keep_triggers(std::size_t car, const dllhost::CarOutput& unsent);

    // --- Double traction (openrts_feature_double_traction).
    // Host: a guest's locomotive group, by its car keys, gets its own
    // keyboard group and handles in the driven train. The guest's controls
    // arrive in apply_guest_control().
    [[nodiscard]] std::string add_guest_driver(const std::vector<std::uint32_t>& cars);
    void remove_guest_driver();
    void apply_guest_control(float throttle, int reverser, std::uint8_t brake, float independent, bool sanding,
                             bool ep_brake, float ep_target);
    [[nodiscard]] const std::shared_ptr<simulation::DriverHandles>& guest_handles() const noexcept { return guest_driver_; }
    // Guest: view the coupled train as its driver, with a local handles block
    // for the locomotive group `cars` (the host applies its controls). The
    // view is the helper's (the host's cab stream); his own train waits.
    [[nodiscard]] std::string drive_as_guest(std::uint64_t id, const std::vector<std::uint32_t>& cars);
    void stop_driving_as_guest();
    [[nodiscard]] bool guest_driver_mode() const noexcept { return guest_mode_; }

    // The world clock the DLLs read (RTS_VAR_TIME, RTS_ISNIGHT): the scene's
    // time of day, s since midnight, and whether the sky is at night.
    void set_world_clock(const double day_time, const bool night) noexcept {
        day_time_ = day_time;
        night_ = night;
    }
    // How lit the world is (SkyState::world_lit) and the weather (0 clear, 1
    // snow, 2 rain): the light conditions of trains without a DLL, the cab
    // lamps' NIGHT_AUTO.
    void set_world_light(const float world_lit, const std::uint8_t weather, const std::uint8_t season = 1) noexcept {
        world_lit_ = world_lit;
        weather_ = weather;
        season_ = season;
    }
    // The cab screens (КЛУБ, САВПЭ ...) of the cab the engineer is in, for
    // this frame, in scene coordinates (filled by submit()).
    [[nodiscard]] const std::vector<ScreenBatch>& screen_batches() const noexcept { return screen_batches_; }
    // Those screens (the batches' `screen`), in scene coordinates.
    [[nodiscard]] const std::vector<ScreenPlane>& screen_planes() const noexcept { return screen_planes_; }
    // The trains' displays drawn on triangles of the scene this frame (a
    // plane of their own, a glowing part of an image: docs/train-displays.md),
    // scene coordinates (filled by submit()).
    struct SceneDisplay {
        WGPUTextureView view = nullptr;
        std::vector<renderer::ScreenImageVertex> vertices;
        bool glow = true; // false: lit by the scene
    };
    [[nodiscard]] const std::vector<SceneDisplay>& scene_displays() const noexcept { return scene_displays_; }
    // The cars drawn this frame (filled by submit()), each with its key, the
    // matrix it was drawn with and its model's box: their moves for the
    // screen's motion and the rays' light kept (renderer::MovingCars).
    [[nodiscard]] const std::vector<renderer::MovingCar>& drawn_cars() const noexcept { return drawn_cars_; }
    // The route's paths, then the ones saved from Track control.
    [[nodiscard]] const std::vector<formats::TrainPath>& route_paths() const noexcept { return paths_; }
    [[nodiscard]] const std::vector<std::string>& consist_list();
    // Where the content's consists lie on disk (for a file dialog).
    [[nodiscard]] std::filesystem::path default_consist_folder();
    // A consist's cars without putting it anywhere (Track control's preview):
    // each car's length and where its front is behind the front of car 0.
    struct ConsistLayout {
        std::string name;
        std::vector<float> lengths;  // car 0 (the front) first
        std::vector<double> fronts;  // metres from the front of car 0
        std::vector<bool> engines;
        double length{};             // the whole train, as Train::length()
        // The cargoes the loaded files' own may be on any of its cars
        // (docs/cargo.md): the kind's code, its name; a consist's only.
        std::vector<std::pair<std::uint16_t, std::string>> own_cargoes;
    };
    // Says which cargo (a kind's code, 0 nothing said) the loaded files' own
    // is, in a place to be sent to a server: on each car that takes such a
    // kind, the loads the consist gives it kept.
    void name_own_cargo(net::ConsolePlace& place, const simulation::OwnCargoChoice& choice) const;
    [[nodiscard]] std::string consist_layout(std::string_view consist, ConsistLayout& layout) const;
    // A placement's train laid out so (a train lifted off the track, put
    // again from Track control: 2026-12-12).
    [[nodiscard]] std::string placement_layout(const net::PlacementTrain& train, ConsistLayout& layout) const;
    // Track control's train menu (2026-11-21, the organiser): the train's
    // cars laid out as a consist's; the train put again at another place
    // (the front of its first car, facing the way it runs; standing still);
    // chocks under its ends (1 its head, 2 its tail: RTS's PlaceDrag).
    [[nodiscard]] std::string train_layout(std::uint64_t id, ConsistLayout& layout) const;
    [[nodiscard]] std::string move_train(std::uint64_t id, const simulation::TrackLocation& head);
    [[nodiscard]] std::uint8_t train_chocks(std::uint64_t id) const;
    [[nodiscard]] std::string set_train_chocks(std::uint64_t id, std::uint8_t chocks);
    // The 3-D cab: the caption of the control under the mouse, and with Alt
    // (`all`) the captions of every control near `eye`.
    void collect_cab_labels(std::vector<WorldLabel>& labels, const glm::vec3& eye, bool all) const;
    // The mouse in the 3-D cab: the ray from `eye` (none: not over the view),
    // a left click, the wheel. A click or the wheel works the switch under it.
    // `release`: the left button was let go (a NONFIXED button comes back).
    // `cursor`: the cursor in RTS's window pixels (the scene scales ours by
    // the view angle), `held`: the left button down (a CONTROLLERX /
    // CONTROLLERY control taken hold of follows the cursor).
    // RTS's car menu (Num3, rts1.exe 0x4121BC): outside the cab, a coupling
    // (within 5 m) or bogie (within twice the car's width) on the screen gets
    // a menu of what a hand can do there (0x415A34 picks, 0x462FC8 builds,
    // 0x463F84 acts); the key again closes it. RTS takes the nearest one;
    // here the one nearest to `aim` (the cursor, else the screen's middle,
    // in clip x / y) is taken, so the one looked at opens, and the cab car's
    // own bogies are offered too.
    void car_menu_key(const glm::vec3& eye, const glm::mat4& view_projection, glm::vec2 aim = {});
    // How far from the aim the car menu's choice shows (as car_menu_key would
    // pick it), to weigh against a pickup's (cargo_view.hpp); nullopt none.
    [[nodiscard]] std::optional<float> car_menu_score(const glm::vec3& eye, const glm::mat4& view_projection, glm::vec2 aim) const;
    // Cargo (cargo_view.hpp): the catalogue the cars' loading comes from, set
    // before the trains are made.
    void set_cargo_catalog(const CargoCatalog* catalog) noexcept { cargo_catalog_ = catalog; }
    struct CargoCar {
        std::size_t unit{}, car{};
        glm::mat4 transform{1.0f}; // its body this frame (at rest on its springs)
        float speed{};             // |m/s|
        float length{};
        simulation::CarCargo* cargo = nullptr;
        std::string label;         // its place in the train and its file
        // A locomotive (fuel and sand from pickups): its train, place in it.
        simulation::Train* train = nullptr;
        bool engine = false, diesel = false;
    };
    // The cars that take cargo, and the locomotives, within `range` of `near`.
    [[nodiscard]] std::vector<CargoCar> cargo_cars(const glm::vec3& near, float range);
    [[nodiscard]] simulation::CarCargo* car_cargo(std::size_t unit, std::size_t car);
    // A car's cargo by its key (the mods' car:Get("Cargo"), stage 6); null: none.
    [[nodiscard]] const simulation::CarCargo* cargo_of(std::uint32_t key) const;
    // Where the cars go to be loaded and unloaded (car_works.hpp), by car
    // key: single player's chosen here once the route's pickups are found
    // (SignalView's walk), a network game's as the server tells them.
    void find_car_works(std::shared_ptr<const formats::RouteDatabase> database, std::vector<assets::RoutePickup> pickups);
    // The cars of this game's own trains that carry something or may, for
    // the open stores (stores_view.hpp): their ids in the simulation, m east
    // and north of the middle of the tile 0,0.
    struct WorkedCar {
        std::uint64_t id{};
        const simulation::CarCargo* cargo{};
        double x{}, z{};
    };
    [[nodiscard]] std::vector<WorkedCar> worked_cars() const;
    [[nodiscard]] CarWorks& car_works() noexcept { return car_works_; }
    [[nodiscard]] HandSwitches& hand_switches() noexcept { return hand_switches_; }
    [[nodiscard]] const CarWorks& car_works() const noexcept { return car_works_; }
    // The script mods' posed nodes of a car (Visual:Node), added to its
    // outside's before it is drawn: the car by its simulation id.
    using ModNodes = std::function<void(std::uint64_t car, const renderer::RenderModel& model, std::vector<renderer::NodeAdjustment>& out)>;
    void set_mod_nodes(ModNodes nodes) { mod_nodes_ = std::move(nodes); }
    // ... and its colours (render.MaterialParam), told right after its
    // outside is submitted (ModelRenderer::set_material).
    using ModColours = std::function<void(std::uint64_t car, renderer::ModelRenderer& renderer)>;
    void set_mod_colours(ModColours colours) { mod_colours_ = std::move(colours); }
    // Where a car's body is this frame (a crane lowering onto it).
    [[nodiscard]] std::optional<glm::mat4> car_body(std::size_t unit, std::size_t car) const;
    // A car's load changed here: its mass follows (the physics reads it),
    // and the network hears of it (take_cargo_changes).
    // `pickup`: the one that changed it (its tile's x and z, its UiD).
    using CargoPickup = std::tuple<std::int32_t, std::int32_t, std::uint32_t>;
    void cargo_changed(std::size_t unit, std::size_t car, std::optional<CargoPickup> pickup = {});
    // The cars whose loads changed here since the last call, at most twice
    // a second: train id, car, its loads (net_session.cpp, 0x461C).
    struct CargoChange {
        std::uint64_t train{};
        std::size_t car{};
        std::vector<simulation::CarLoad> loads;
        std::optional<CargoPickup> pickup;
    };
    [[nodiscard]] std::vector<CargoChange> take_cargo_changes(double now);
    // Another computer's car loaded (0x461C): its loads, its mass with them.
    void apply_remote_cargo(std::uint64_t train, std::size_t car, std::vector<simulation::CarLoad> loads);
    [[nodiscard]] bool car_menu_open() const noexcept { return car_menu_.has_value(); }
    // --capture-menu: pick item `id` of the open menu (done in update());
    // the menu (or the last one) and its car's state as text.
    void choose_car_menu_item(int id) {
        if (car_menu_) car_menu_choice_ = id;
    }
    // --capture-uncouple: the Train window's "uncouple here" before car `index`
    // of the driven train (done in update(), the train standing).
    void uncouple_driven(std::size_t index) { pending_uncouple_ = index; }
    // The driven train coupled to the train standing at its front (or rear)
    // end, as the car menu's "Couple" (a test, --capture-couple).
    void couple_driven(bool front) { pending_couple_ = front; }
    // --capture-drive: train `index` (in the trains' order) becomes the driven one.
    void drive_unit(std::size_t index);
    // A test (--capture-board): the engineer on the ground at a cab door of
    // car `car` of the driven train.
    void stand_at_cab_door(std::size_t car);
    // A test (--capture-hand-switch): the engineer on the ground 2.5 m beside
    // the hand switch nearest to the driven train's first car; the report
    // prints its branch and the prompt shown.
    void stand_at_hand_switch();
    void report_hand_switch() const;
    // --capture-screen-click: as a mouse click on that screen object of the driven cab.
    void click_screen(std::uint32_t display, std::size_t object);
    // --capture-display-click: as the mouse's click at (x, y) (its pixels)
    // of the driven cab's car's display `display`; false: no such display.
    bool click_display(const std::string& display, float x, float y);
    // A test (--capture-passage): the engineer on foot in car `car`'s cab or
    // salon, at its passage door towards the next car, the door opened.
    void stand_at_passage(std::size_t car);
    [[nodiscard]] std::string car_menu_report() const;
    // The pneumatics inspector on car `car` of the driven train
    // (--capture-air-inspector) and what it shows.
    void open_air_inspector(std::size_t car);
    // What is set for a car over its file's values (the script mods' world
    // knows: GameModWorld::car_overrides), for the car's inspector.
    void set_car_overrides(std::function<std::vector<simulation::CarDataStore::Row>(const simulation::Train&, std::size_t)> source) {
        car_overrides_ = std::move(source);
    }
    // The cars' data before a train is built (mods/train_spawn.hpp: the
    // steps the server takes too; in single player the mods' say,
    // trains.Spawning): the scene's hook, called with the train's draft and
    // the way to build it from its cars as they stand. Empty: every train
    // is built from its files.
    using CarSpawning = std::function<mods::SpawnOutcome(const mods::SpawnTrain&, const mods::SpawnBuild&)>;
    void set_car_spawning(CarSpawning spawning) { car_spawning_ = std::move(spawning); }
    [[nodiscard]] std::string air_inspector_report() const { return air_inspector_.report(); }
    // For the capture report: lights, pantographs, the line, cables, the
    // native plugin, of every train.
    [[nodiscard]] std::string systems_report() const;
    // The driven train's engines' air and ЭПТ, a line (--capture-air).
    [[nodiscard]] std::string air_report() const;
    void pointer(const glm::vec3& eye, const std::optional<glm::vec3>& direction, bool click, bool shift, float scroll,
                 bool release = false, const glm::vec2& cursor = {}, bool held = false);
    // On foot by a car: its ExteriorDoor under the mouse (openRTS: a click
    // opens or shuts it, as Enter there does).
    void outer_door_pointer(const glm::vec3& eye, const glm::vec3& direction, bool click);
    // Car `i` of unit `u`: open or shut its ExteriorDoor `door` (a cab's
    // door: the cab's of the same name, which the outer one follows).
    void work_outer_door(std::size_t u, std::size_t i, std::size_t door);
    [[nodiscard]] bool engineer_inside() const noexcept { return engineer_.inside(); }
    // The view from inside his cab or salon: not while the car view has the
    // camera (F3).
    [[nodiscard]] bool viewing_inside() const noexcept { return engineer_.inside() && car_view_ == CarView::off; }
    // The eye back from a screen of the cab the wheel took it to, smoothly
    // (the * key: TME's CameraReset does the same).
    void restore_screen_focus() { engineer_.release_focus(); }
    // The engineer sits in a cab's chair and the view is his.
    [[nodiscard]] bool seated_in_cab() const noexcept { return engineer_.mode() == Engineer::Mode::seated && car_view_ == CarView::off; }
    // F3: the camera orbits the train's first car, then its last, then back.
    void car_view_key(ViewerCamera& camera);
    // F7: car numbers on the side of each car facing `eye`, within `range`.
    void collect_car_numbers(std::vector<WorldLabel>& labels, const glm::vec3& eye, float range) const;
    // Gives train `id` this path (built on the network); an error text on failure.
    [[nodiscard]] std::string assign_path(std::uint64_t id, simulation::PathPlan plan);
    [[nodiscard]] std::string assign_route_path(std::uint64_t id, const formats::TrainPath& path);
    void clear_path(std::uint64_t id);
    [[nodiscard]] std::string set_role(std::uint64_t id, Role role);
    // A traffic train's settings: as set (zeros: the defaults), and the
    // values it runs by now (the defaults filled in); set: in force at once.
    [[nodiscard]] TrafficTuning traffic_tuning(std::uint64_t id, bool in_force) const;
    void set_traffic_tuning(std::uint64_t id, const TrafficTuning& tuning);
    // RTS's Cast to PLAYER (true: its DLLs run beside the driven train's)
    // or STATIC (false: asleep, its DLLs parked with their state).
    [[nodiscard]] std::string set_live(std::uint64_t id, bool live);
    [[nodiscard]] std::string remove(std::uint64_t id);
    // Uncouples train `id` before car `index` (end cocks closed, couplers left open).
    [[nodiscard]] std::string uncouple_at(std::uint64_t id, std::size_t index);
    // A consist put on the track with its front at `where`, facing along it.
    // `category`: its type for the speed posts (the ТЧД console's Прочий /
    // Пассажирский / Грузовой; none: by its cars); `start_state`: its DLLs'
    // start when the player takes it (an activity's TrainState: 0 cold, with
    // no air at all and the pantographs down; 1 on and standing; -1 running;
    // none: the Train window's).
    [[nodiscard]] std::string spawn(std::string_view consist, const simulation::TrackLocation& where, Role role,
                                    std::optional<simulation::TrainCategory> category = std::nullopt,
                                    std::optional<int> start_state = std::nullopt, std::uint8_t chocks = 0,
                                    const simulation::OwnCargoChoice& own_cargo = {});
    // The consist editor's "Show on the track" (docs/consist-editor.md): a
    // consist put down as spawn() does, to stand asleep and cold: it never
    // becomes the player's and no DLL of its cars is run. `id`: the train
    // made, `length`: its cars' lengths together, m, `head` and `tail`: its
    // two ends on the track. remove_train() takes it off.
    [[nodiscard]] std::string put_asleep(std::string_view consist, const simulation::TrackLocation& where, std::uint64_t& id, double& length,
                                         simulation::TrackPoint& head, simulation::TrackPoint& tail);
    // The editor's data of cars (docs/car-editor.md): companions by their
    // paths in the game's files, read in place of those there by every car
    // made from now on ("" none); and whether a car of the trains here was
    // made with other ones. `route`: the open project's built one, whose
    // models the cars' points name (empty: the route here).
    void set_car_companions(const std::map<std::string, std::string>& companions, const core::VirtualPath& route = {});
    [[nodiscard]] bool cars_outdated() const;
    // Saves train `id`'s path as <user_path_folder>/<name>.pat (never into the route).
    [[nodiscard]] std::string save_path(std::uint64_t id, const std::string& name);
    // The camera follows train `id` (0: the driven train).
    void follow_train(std::uint64_t id);
    // The player chose train `id` on Track control ("Jump to train"): the
    // camera follows it, and F5 shows it till he takes a cab again (else
    // F5 shows his own train: shown_unit).
    void jump_to_train(std::uint64_t id);
    // The route's signals, for the test drivers (next signal and its aspect).
    void set_signals(const simulation::SignalSystem* signals) noexcept { signals_ = signals; }
    // The ALSN codes the track gives the trains (viewer_scene updates it).
    void set_alsn(const simulation::AlsnSystem* alsn) noexcept { alsn_ = alsn; }
    [[nodiscard]] const simulation::SignalSystem* signals() const noexcept { return signals_; }
    // The brakes' presets of the Train window: as RTS has them, the realistic
    // air with every openRTS device, or the player's own (any of them changed
    // by hand), remembered as brakes_custom and given back when chosen again.
    struct BrakeSet {
        bool realistic = false; // realistic_air
        int dll_air = 0;        // DllAir
        bool gauges = false;    // gauges_openrts_air
        int rails = 0;          // rails
        bool limit = false;     // limit_brake_force
        bool stability = false; // distributor_stability
        int condition = 0;      // brake_condition (0: none)
        int pressing = 100;     // brake_pressing, %
        bool operator==(const BrakeSet&) const = default;
    };
    [[nodiscard]] BrakeSet brake_set() const noexcept;
    void apply_brake_set(const BrakeSet& set);
    // Text about train `id`'s path: leg, reserved way, what it waits for.
    [[nodiscard]] std::string path_status(std::uint64_t id) const;
    // RTS's information keys (docs/reverse/dispatcher.md): F5 a page of the
    // train's cars (again: the next page; with Shift: the train as a whole),
    // Ctrl+F5 the speed limits and the kilometre, F6 the stations ahead.
    void car_info_key(bool shift);
    // openRTS's couplers' jerks since the last take (a joint pulled out to
    // its end, Train's coupler_jerk events): the joint's place in the
    // scene and how fast it opened, m/s; for their sound (coupler_sounds.hpp).
    struct CouplerJerk {
        std::size_t unit{};
        std::uint32_t car{}; // the car before the joint
        float speed{};
        glm::vec3 at{};
    };
    [[nodiscard]] std::vector<CouplerJerk> take_coupler_jerks();
    void update_car_view(ViewerCamera& camera);
    void toggle_limits_panel() noexcept { limits_panel_ = !limits_panel_; }
    void toggle_stations_panel() noexcept { stations_panel_ = !stations_panel_; }
    // Ctrl+F11 (openRTS): the САВПЭ's timetable while driving (docs/savpe.md).
    void toggle_savpe_timetable();
    // Ctrl+F4: the profile strip at the top (profile_strip.hpp); remembered as profile_strip.
    void toggle_profile_strip();
    // F4: the driver's summary (TME's DrivingHudWindow, the design's
    // 382x511 panel at the top right): moving or standing, the speed and
    // its limit, the acceleration, the pressures, the next signal and
    // platform, the time and the frame rate.
    void toggle_drive_panel();
    // The names of signal objects (the route database's), for the F4 panel.
    void set_signal_names(std::function<std::string(std::uint32_t object)> names) { signal_names_ = std::move(names); }
    // A signal that shows a wrong light, reported from the F4 card; empty: no server takes such reports.
    void set_signal_report(std::function<void()> report) { signal_report_ = std::move(report); }
    // The codes in the rails under the trains' ends, as the server tells them now: all of them (a train not among
    // them reads the signals). `time`: another one, another word of the server's.
    struct RailsTold {
        std::uint64_t train{};
        simulation::RailCodes codes;
        std::uint32_t time = 0;
    };
    void set_rail_codes(const std::vector<RailsTold>& told);
    // Called with every train before they step (after this frame's put
    // down ones are on the track): the signals take the new ones in, so a
    // train's first step has its signal ahead (SignalView::take_new_trains).
    void set_signal_intake(std::function<void(std::span<const simulation::Train* const>)> intake) { signal_intake_ = std::move(intake); }
    void draw_hud();
    void draw_air_inspector();
    AirInspector air_inspector_; // F5's right click on a car: "Pneumatics inspector"
    std::function<std::vector<simulation::CarDataStore::Row>(const simulation::Train&, std::size_t)> car_overrides_;
    CarSpawning car_spawning_; // the cars' data before a train is built (set_car_spawning)
    // Where Track control keeps saved paths: user_paths/<route> in
    // user_data_directory().
    [[nodiscard]] std::filesystem::path user_path_folder() const;

private:
    struct Car;
    struct Unit;
    [[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>> pick_car(const glm::vec3& eye,
                                                                             const glm::mat4& view_projection,
                                                                             glm::vec2 aim) const;
    [[nodiscard]] std::size_t car_view_index(const Unit& unit) const;
    struct Pose {
        glm::vec3 front{}, rear{};
        float front_heading{}, rear_heading{};
    };
    void request_models(renderer::ModelLibrary& library);
    void fit_shapes(renderer::ModelLibrary& library);
    void apply_handles(const SceneInput& input);
    void step_trains();
    // «Ток по маршруту» in single player (route_supply_step).
    void route_supply_step();
    // Uncouples unit `unit` behind car `index - 1`; the driver stays with
    // the part he drives from (the cab's car, else the master engine).
    // `announce` false: a cut the server made, not told to it again. `order`:
    // a scenario's UncoupleCars, which says itself which part goes and as what.
    void split(std::size_t unit, std::size_t index, bool close_cocks, bool keep_open, bool announce = true,
               const ActivityCutOrder* order = nullptr);
    // The cars the cab and the engineer are in (Car::key), taken before the
    // driven train's cars change.
    struct DrivenKeys {
        std::uint32_t cab{}, engineer{};
    };
    [[nodiscard]] DrivenKeys driven_keys() const;
    // Puts the keyboard driver on the driven train again (new master after
    // the cars changed), keeping the handles. With `keep` (cars coupled on
    // or cut off): the DLLs, the cab and the engineer stay with their cars,
    // as RTS keeps them (0x469ED8 / 0x469858); else they start again.
    void reattach_driver(const DrivenKeys* keep = nullptr);
    bool keep_attached(const DrivenKeys& keep);
    // The DLL host's trains (RTS: every train the player has been in keeps
    // its DLLs running, 0x424488): the driven unit first, then the parts cut
    // off from it (Unit::host), in units_ order. Made again after every
    // change; the step checks it is still so. Their DLL engines get their
    // controllers (the standing ones: an AI unit keeps its driver).
    bool reconsist_host();
    [[nodiscard]] bool host_current() const;
    std::vector<std::vector<std::uint32_t>> host_keys_; // each host train's car keys at the last reconsist
    // What car `i` of unit `u` gets from its DLL (none: not in the host).
    [[nodiscard]] const dllhost::CarOutput* dll_output(std::size_t u, std::size_t i) const;
    // The track's limit for a unit, its scenario's SetSpeedLimit under it.
    [[nodiscard]] simulation::SpeedLimit limit_of(const Unit& unit) const;
    [[nodiscard]] bool dll_car(std::size_t u, std::size_t i) const;
    // The driven unit is one the host already runs (a part cut off): the
    // player takes it over without a new Init (RTS 0x468C74 binds once).
    bool take_over_host_unit();
    // The 3-D cab of car `player` of the driven unit (none: the first engine).
    void attach_cab(std::size_t player);
    [[nodiscard]] simulation::Train& driven();
    [[nodiscard]] const simulation::Train& driven() const;
    void update_listener(const ViewerCamera& camera);
    void update_sound(float elapsed, const ViewerCamera& camera, audio::AudioEngine& sound);
    void list_consists();
    [[nodiscard]] float alpha() const noexcept;
    [[nodiscard]] Pose pose(const Unit& unit, std::size_t car) const;
    // Car `car`'s velocity, m/s of game time, scene: along it (rear to
    // front, as drawn) times its speed from the simulation (towards the
    // train's front); its sounds' Doppler goes by it.
    [[nodiscard]] glm::vec3 car_velocity(const Unit& unit, std::size_t car) const;
    [[nodiscard]] float cars_lift(const Unit& unit, std::size_t car) const;
    [[nodiscard]] std::optional<float> ground_height(const glm::vec3& point) const;
    [[nodiscard]] std::optional<Pose> slid_pose(const Unit& unit, std::size_t car) const;
    void collide_slides(renderer::ModelLibrary& library);
    [[nodiscard]] glm::vec3 local(const simulation::TrackPoint& point) const;
    [[nodiscard]] glm::vec3 local(const formats::RoutePosition& position) const;
    // How a unit is made for the mods' say on it (trains.Spawning).
    struct UnitSpawn {
        bool ask = true;                                  // false: a preview, not a train of the world
        const simulation::TrackLocation* place = nullptr; // where it is to stand, when known as it is made
    };
    // A consist's cars and train, its stock appended to `stock`.
    [[nodiscard]] std::string make_unit(std::string_view consist, Unit& unit,
                                        std::vector<std::unique_ptr<formats::WagonDefinition>>& stock,
                                        UnitSpawn spawn = UnitSpawn{true, nullptr}) const;
    // The same from its cars, front to back.
    [[nodiscard]] std::string make_unit_from(std::string name, const std::vector<formats::ConsistEntry>& entries, Unit& unit,
                                             std::vector<std::unique_ptr<formats::WagonDefinition>>& stock,
                                             const std::vector<std::uint32_t>& keys,
                                             const std::vector<std::array<float, 4>>& stand_ins = {},
                                             UnitSpawn spawn = UnitSpawn{true, nullptr}) const;
    [[nodiscard]] std::string make_unit_from(std::string name, const std::vector<formats::ConsistEntry>& entries, Unit& unit,
                                             std::vector<std::unique_ptr<formats::WagonDefinition>>& stock) const;
    [[nodiscard]] std::string load_situation(const std::filesystem::path& file);
    // `skip_broken`: a train that cannot be made (its stock missing) is left
    // out, the log says why; else none of them is put on the track.
    [[nodiscard]] std::string put_back(std::vector<PlacedTrain> saved, const std::string& source, bool skip_broken = false);
    void apply_start_view(ViewerCamera& camera);
    // The scenario's trains (request_activity).
    [[nodiscard]] std::string start_activity(const formats::Activity& activity, const core::VirtualPath& folder);
    // A WagonGroup on `unit`'s cars as RTS's 0x4FA374: the range's ends (a
    // negative first: the first car; a last out of the train: the last),
    // chocks and the end bits at the first car's front and the last car's
    // rear, the handbrake and Cold on every car between.
    void apply_wagon_group(Unit& unit, const formats::ActivityWagonGroup& group);
    static void raise_scenario_pantos(Unit& unit, const formats::ActivityTrain& train);
    // A consist from the scenario's own folder (nullopt: none there).
    [[nodiscard]] std::optional<formats::ConsistDefinition> activity_consist(std::string_view name) const;
    // A path from the scenario's own folder, else the route's.
    [[nodiscard]] const formats::TrainPath* find_activity_path(std::string_view name) const;
    // Where a train's rear stands at a path's start, facing along its first
    // leg; at `start` facing `heading` (nullopt: no track within 20 m).
    [[nodiscard]] std::optional<simulation::TrackLocation> path_rear(const formats::TrainPath& path) const;
    [[nodiscard]] std::optional<simulation::TrackLocation> placement_rear(const formats::RoutePosition& start,
                                                                          const formats::RoutePosition& heading) const;
    [[nodiscard]] std::optional<simulation::TrackLocation> rear_towards(std::uint32_t node, double offset,
                                                                        const glm::vec3& direction) const;
    // How far a train's nearer end is from the player's train's head, m on
    // the ground (0: the player's own, or no place yet).
    [[nodiscard]] float distance_to_player(const Unit& unit) const;
    // The nearest of the unit's cars to `point` (scene coordinates), m on
    // the ground; 0 for a unit with no place yet.
    [[nodiscard]] float distance_to(const Unit& unit, const glm::vec3& point) const;
    // Car shapes are loaded for the trains within train_load_range of the
    // camera or of the player's train, and let go once no train within
    // train_keep_range uses them: a scenario's trains all along the line held
    // 12.8 GB of textures on a 16 GB card (Novokuznetsk, 66 trains).
    static constexpr float train_load_range = 4000.0f;
    static constexpr float train_keep_range = 6000.0f;
    [[nodiscard]] bool train_near(const Unit& unit, float range) const;
    void let_go_far_shapes(renderer::ModelLibrary& library);
    std::optional<glm::vec3> camera_eye_; // the last update's
    std::unordered_map<std::string, core::VirtualPath> train_shapes_; // car and freight shapes asked of the library
    std::function<bool(const std::string&)> shape_keeper_;
    std::chrono::steady_clock::time_point shapes_checked_{};
    // Shapes of cars and of their freight asked of the loader (by key): one
    // load each for every train.
    std::unordered_set<std::string> shapes_asked_;
    // The loads on their way by shape key, the cars' and the freight's (and
    // the cargo's): held here, not by the car, so a train removed or rebuilt
    // mid-load (a network game's train sent again, a coupling, a cut) loses
    // none and leaves no shape asked for ever with no car ever drawn.
    std::unordered_map<std::string, std::future<renderer::StreamedModelAsset>> shape_loads_;
    std::unordered_map<std::string, std::future<renderer::StreamedModelAsset>> freight_loads_;
    // Shapes whose file failed to load (never asked again), and how often a
    // shape that went missing on its way to the library was asked again.
    std::unordered_set<std::string> shapes_failed_;
    // Whether a car's folder has an engine (assets::engine_folder), by folder.
    [[nodiscard]] bool engine_folder(const std::string& folder);
    std::unordered_map<std::string, bool> engine_folders_;
    std::unordered_map<std::string, int> shape_retries_;
    std::shared_ptr<const formats::Activity> pending_activity_;
    std::vector<std::pair<ActivityId, ActivityId>> activity_couplings_; // take_activity_couplings
    std::vector<ActivityCut> activity_cuts_;                             // take_activity_cuts
    std::map<ActivityId, UncoupleRule> uncouple_rules_;                  // SetDefaultUncouple
    std::set<std::uint32_t> services_held_;                              // ChangeServiceStartupType NONE
    std::map<ActivityId, float> activity_speed_limits_;                  // SetSpeedLimit, m/s
    std::vector<ActivityFailure> activity_failures_;                     // take_activity_failures
    double activity_valves_left_ = 0.0;                                  // ApplyEmergencyBrake's s left
    double activity_clock_ = -1.0;                                       // the day's s at the last update_traffic
    void shut_activity_valves();
    // A scenario's PLAYER train: the driven one, or one waiting for the player.
    [[nodiscard]] bool activity_players(const Unit& unit) const;
    core::VirtualPath pending_activity_folder_;
    std::optional<core::VirtualPath> activity_folder_;
    std::vector<formats::TrainPath> activity_paths_;
    bool activity_started_ = false;
    std::optional<formats::RoutePosition> start_point_; // StartView::position
    StartView start_view_ = StartView::none;
    bool starts_in_cab_ = false; // the start view asked for (start_view_ is cleared once applied)
    // The driven train was just made (load, put_back): its DLLs' Init gives
    // it its air (LegacyCab::attach `fresh`).
    bool fresh_train_ = false;
    std::filesystem::path pending_situation_;
    // A saved game being put back (load_game): each train's extras by its
    // first car's key, applied once the trains stand and their shapes are
    // fitted; the DLLs' states, once the host has the cars.
    struct SavedTrain {
        std::uint32_t first_key{};
        std::string state;  // Train::save_state's text
        std::string path;   // a route path's file it followed (else its service's)
        std::size_t leg{}, mark{};
        bool has_route = false;
        ScenarioTraffic scenario;
        std::optional<std::string> speeds; // the scenario's as they stood (saved_traffic.hpp)
        // Cargo loaded at pickups, by car (cargo_view.hpp).
        std::vector<std::pair<std::size_t, simulation::CarLoad>> cargo;
        std::vector<std::pair<std::size_t, std::string>> destinations; // by car: CarWorks::line
    };
    std::vector<SavedTrain> pending_game_;
    // Placements: the picked cars by train id (their keys); the preview of a
    // placement read, made but not on the track yet.
    bool selecting_ = false;
    std::map<std::uint64_t, std::set<std::uint32_t>> selection_;
    std::array<char, 64> placement_name_{};
    int placement_choice_ = -1;
    std::vector<Unit> preview_units_;
    void clear_preview_units(); // and their cars' ids retired
    std::vector<std::unique_ptr<formats::WagonDefinition>> preview_stock_;
    std::vector<std::string> preview_trains_; // each preview train's included placement (empty: its own)
    bool preview_blocked_ = false;
    bool placement_checked_ = false; // OPENRTS_PLACEMENT_CHECK done
    std::string preview_name_;
    // A placement of placement_folder() by name (included ones).
    [[nodiscard]] std::optional<std::string> placement_text(const std::string& name) const;
    [[nodiscard]] std::filesystem::path placement_folder() const;
    [[nodiscard]] std::vector<std::string> placements() const;
    [[nodiscard]] std::string save_placement(const std::string& name) const;
    [[nodiscard]] std::string preview_placement(const std::filesystem::path& file);
    [[nodiscard]] std::string place_preview();
    void draw_placements();
    std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> pending_dlls_;
    int pending_dll_tries_ = 0;
    float pending_game_wait_ = 0.0f; // s the saved trains waited for their shapes
    bool pending_engineer_in_cab_ = false;
    // Where he was in the cab (its car in the driven train, his spot), put
    // back with him (a debug view in the cab, 2026-11-30).
    std::optional<std::pair<std::size_t, Engineer::Spot>> pending_engineer_spot_;
    void apply_saved_game();
    // The route path each train was given (assign_route_path), for a save.
    std::unordered_map<std::uint64_t, std::string> route_path_of_;
    std::vector<PlacedTrain> pending_trains_;
    std::string pending_trains_source_;
    std::set<std::uint64_t> shared_sound_; // take_sound
    std::set<std::uint64_t> boardable_;    // set_boardable
    bool network_game_ = false;            // set_network
    bool console_ = false;                 // set_console
    bool walk_toggle_asked_ = false;       // ask_walk_toggle
    std::vector<CarAction> car_actions_;   // take_car_actions
    std::vector<Coupling> couplings_;      // take_couplings
    std::vector<Cut> cuts_;                // take_cuts
    bool structure_by_server_ = false;     // set_structure_by_server
    std::vector<CouplingAsk> coupling_asks_; // take_coupling_asks
    std::vector<CutAsk> cut_asks_;           // take_cut_asks
    std::map<std::pair<std::uint64_t, std::uint64_t>, double> coupling_asked_at_; // ask_coupling: a pair's last ask (steady s)
    std::string board_prompt_;             // Enter at another cab's door (his other trains, the far end of his own)
    // Hand switches (RTS 0x414D24 / 0x4121BC): the junction the engineer on
    // foot stands by, and the throws a network game sends to the server.
    [[nodiscard]] std::optional<std::uint32_t> junction_at_hand(const glm::vec3& eye);
    void throw_by_hand(std::uint32_t node);
    std::vector<std::pair<std::uint32_t, simulation::TrackPoint>> junction_spots_; // junction node, its world object
    bool junction_spots_built_ = false;
    HandSwitches hand_switches_;
    std::uint32_t test_hand_switch_ = 0; // stand_at_hand_switch
    std::vector<std::pair<std::uint32_t, std::uint32_t>> junction_throws_; // take_junction_throws
    std::vector<GuestAsk> guest_asks_;
    // A DLL's ShellExecute: waiting for the player's answer, refused this run.
    std::vector<std::string> shell_asks_, shell_refused_;
    void take_shell_asks();
    void draw_shell_asks();
    bool guest_boarding_ = false;
    std::set<std::uint64_t> others_trains_; // set_others_trains
    bool guest_hands_ = true;
    // The cabs of engines he is not in, by car key: the ones he stood at
    // (their doors for boarding) and the ones he left, kept with their
    // doors as he left them (RTS keeps each car's cabin, wagon +556); a car's
    // outer doors follow its cab's.
    std::map<std::uint32_t, std::unique_ptr<CabView>> board_cabs_;
    // A car's cab let go, and the pointers kept to it with it.
    void drop_board_cab(std::uint32_t key);
    // The car's components in this world (car_components.hpp): kept by its
    // CarId, gone with it; its doors, lights, pantographs.
    [[nodiscard]] simulation::CarComponents& components_of(const Car& car) const;
    [[nodiscard]] simulation::CarDoors& doors_of(const Car& car) const;
    [[nodiscard]] simulation::CarLights& lights_of(const Car& car) const;
    [[nodiscard]] simulation::CarPantographs& pantographs_of(const Car& car) const;
    // Its sounds as data (step 5 part 4): the triggers and events queued
    // till update_sounds plays them, its DLL's SMS variables.
    [[nodiscard]] simulation::CarSounds& sounds_of(const Car& car) const;
    // After a step: each car's DLL SMS variables into its sounds.
    void take_sound_variables();
    // A cab view of the car, its state the car's (CarCab): `engine_path` the
    // engine's file name even if the definition has no engine block.
    [[nodiscard]] std::unique_ptr<CabView> make_cab(const Car& car, bool engine_path = false) const;
    mutable simulation::CarComponents no_components_; // components_of() of a car not in this world
    // The car's outer doors' frames, for drawing its shape.
    void add_door_frames(const Car& car, std::vector<renderer::NodeAdjustment>& adjustments) const;
    struct BoardTarget {
        std::uint64_t train{};
        std::size_t car{};
        std::size_t door{};
    };
    // The cab door nearest to his feet: of another car of the driven train
    // (the far end of a multiple unit), or of another train of his.
    [[nodiscard]] std::optional<BoardTarget> board_target(const glm::vec3& feet);
    // On the ground at the door of car `car` of the driven train: that car is
    // his, its cab driven from as when he walks into it; the same Enter then
    // climbs in.
    void walk_up_to_cab(std::size_t car, const glm::vec3& feet);
    // Car `car` of the driven train's cab, as he found it at its door (the
    // one board_target read, taken), else a new one.
    [[nodiscard]] std::unique_ptr<CabView> take_cab(std::size_t car);
    // The cab of car `car` of the driven train, which he leaves, kept.
    void keep_cab(std::size_t car, std::unique_ptr<CabView> cab);
    // Sounds of trains taken away: stopped at the next sound update (a
    // sound object dropped while it plays leaves its loops running).
    std::vector<std::unique_ptr<audio::SoundInstance>> retired_sounds_;
    void retire_sounds(Unit& unit);
    // A train taken off (remove_train): its cars' definitions in stock_ that
    // no car holds any more, freed.
    void release_stock(const std::vector<const formats::WagonDefinition*>& gone);
    std::uint64_t add_unit(const PlacedTrain& train, bool remote, std::string* error);
    // The cab's switch frames and display values one step back (CabView::Blend).
    std::vector<float> cab_switch_frames_before_, cab_display_values_before_;
    std::size_t cab_before_car_ = SIZE_MAX;
    // The air the cab's gauges showed one simulation step back: the model's
    // air is read at 20 Hz, so without this the needles stepped with it.
    CabView::AirGauges cab_air_before_;
    bool cab_air_before_valid_ = false;
    std::string save_when_placed_;
    std::array<char, 64> situation_name_{}; // the Train window's name for a situation to save
    int situation_choice_ = -1;
    // Controllers as the unit's role wants them.
    void attach_role(Unit& unit);
    [[nodiscard]] Unit* find_unit(std::uint64_t id);
    [[nodiscard]] const Unit* find_unit(std::uint64_t id) const;
    // A scenario's train not on the track yet (start_activity): traffic, and
    // the standing and the player's other trains whose time comes later.
    struct TrafficPlan {
        ActivityId id{};
        std::int32_t start{};               // s into the day
        std::optional<std::int32_t> remove; // TrainRemoveTime
        bool started = false;               // started, or given up
        bool waiting = false;               // CHECK_IF_BUSY: its place was taken
        bool on_spawn = false;              // no TrainStartTime: only a SpawnTrain brings it
    };
    // A scenario's block point (service 0: a global one).
    struct ActivityBlock {
        std::uint32_t service{};
        const formats::ActivityBlockPoint* point = nullptr;
        bool released = false; // by its own ReleaseOn... condition
    };
    // The service's path to the unit's train in the dispatcher, with the
    // block points that hold it; empty, or why not.
    // `file`: another path than the service's own (NewPathLoad).
    std::string give_activity_path(Unit& unit, const formats::ActivityService& service, const std::string& file = {});
    [[nodiscard]] float drive_by_path(const Unit& unit, float most) const; // OPENRTS_DRIVE=path:<m/s>
    // The train over to `to` (AssignService, UncoupleCars's NewID).
    void give_service(Unit& unit, ActivityId to, const ActivityAssignment& how);
    [[nodiscard]] std::vector<simulation::RouteBlock> activity_blocks(const formats::ActivityService& service, ActivityId train,
                                                                      const simulation::TrainRoute& route) const;
    void start_traffic(TrafficPlan& plan);
    [[nodiscard]] simulation::TrafficSettings scenario_traffic_settings(const formats::ActivityTrain& train) const;
    // Once a frame: traffic due starts, block points release by their
    // times and trains, traffic at its end (or remove time) goes.
    void update_traffic();
    // The player's train's timetable (simulation/timetable.hpp): the
    // TrainSchedule of its train in the service whose path it has, found on
    // that path; F6 shows it (RTS 0x466F70), Ctrl+Num7 starts the boarding
    // at a stop.
    simulation::Timetable timetable_;
    std::string timetable_service_; // the service's name, F6's title
    std::uint32_t timetable_train_{};
    std::uint64_t timetable_owner_{}; // the train it is for (another one in front: it goes)
    float route_tolerance_{};       // the route's TimetableTollerance
    std::optional<std::size_t> timetable_hint_; // the stop whose boarding key was last told
    void set_timetable(const Unit& unit, const formats::ActivityService& service);
    // The train against its path; nothing while it is off it.
    [[nodiscard]] std::optional<simulation::TimetableTrain> timetable_train(const Unit& unit) const;
    void update_timetable(const SceneInput& input, float elapsed);
    void draw_timetable(const Unit& unit);

public:
    // Each stop: planned and noted times, the distance, the boarding (--capture-boarding).
    [[nodiscard]] std::string timetable_report() const;
    // The route (its folder) the trains run on.
    [[nodiscard]] const core::VirtualPath& route() const noexcept { return route_; }

private:
    // Another train's cars stand where `train` is (CHECK_IF_BUSY).
    [[nodiscard]] bool traffic_place_taken(const simulation::Train& train) const;
    std::shared_ptr<const formats::Activity> activity_; // the scenario running
    std::vector<TrafficPlan> traffic_plans_;
    std::vector<ActivityBlock> activity_block_list_;
    std::vector<ActivityId> traffic_started_; // take_activity_started
    double traffic_logged_ = -1.0e9;          // the time of day the traffic was last logged
    void load_user_paths();
    // The unit the information panels describe (F5, Ctrl+F5): one chosen
    // on Track control and followed still, else the train he is in or was
    // last in (driven, or aboard another's), else the followed one.
    [[nodiscard]] const Unit* shown_unit() const;
    // Platforms ahead of the unit's leading end: (station and platform, metres).
    // F6: the stations and stops ahead (RTS 0x466F70) and, openRTS, the
    // sidings, nearest first; a name like "%3 мост" (a mark for the
    // announcer, САВПЭ) only with service_marks_.
    struct PlaceAhead {
        std::string name;
        double distance{};
        bool siding = false;
    };
    [[nodiscard]] std::vector<PlaceAhead> stations_ahead(const Unit& unit) const;

    std::shared_ptr<const core::Vfs> vfs_;
    core::VirtualPath route_;
    formats::RoutePosition origin_;
    formats::RoutePosition route_start_; // the .trk's: the first origin
    // The ground under a point (ground_height), made on its first use; the
    // map editor's tiles over the route's.
    mutable std::unique_ptr<assets::HeightField> ground_;
    mutable std::map<std::pair<std::int32_t, std::int32_t>, std::shared_ptr<const assets::HeightGrid>> ground_tiles_;
    const std::vector<renderer::StreamedInstance>* obstacles_ = nullptr;
    simulation::TrackNetwork* network_ = nullptr;
    std::string consist_;
    std::vector<std::unique_ptr<formats::WagonDefinition>> stock_;
    std::unique_ptr<CargoSystem> cargo_;
    std::vector<std::array<float, 3>> cargo_centres_;
    [[nodiscard]] static glm::mat4 car_light_local(const formats::LightDefinition& light, const formats::LightState& s, bool turned);
    // The inspector's held light (hold_car_light): its type, light, State.
    const formats::WagonDefinition* held_light_type_ = nullptr;
    std::size_t held_light_ = 0, held_light_state_ = 0;
    // This world's cars (cars as entities, step 1: docs/car-architecture.md):
    // every car's key is its CarId here. Mutable: units are made by const
    // members.
    mutable simulation::CarRegistry car_registry_;
    std::vector<Unit> units_; // [0]: the driven train; the rest: cuts and trains from Track control
    std::unique_ptr<simulation::Dispatcher> dispatcher_;
    std::unique_ptr<simulation::SpeedLimits> limits_;
    std::unique_ptr<simulation::Electrification> electrification_;
    // route_supply_step: by train, its route and leg and how far along the
    // leg its pieces were given its current.
    struct RouteSupplied {
        const simulation::TrainRoute* route = nullptr;
        std::uint64_t made = 0; // its number (TrainRoute::made)
        std::size_t leg{};
        double to{};
    };
    std::map<std::uint64_t, RouteSupplied> route_supplied_;
    int start_state_ = -1;
    bool start_chocks_ = false;
    simulation::LineSupply line_;   // the driven train's, last step
    bool line_engines_ = false;     // the driven train has electric engines
    // The ALSN's frequency on the track under the player's cab (Hz, 0
    // unknown): the last live line's (25 AC, 50 DC), kept over a wire
    // without voltage (a neutral section) or none; 50 off electrified routes.
    float alsn_frequency_ = 0.0f;
    const simulation::SignalSystem* signals_ = nullptr;
    const simulation::AlsnSystem* alsn_ = nullptr; // the codes the track gives
    std::uint64_t follow_id_ = 0;
    std::uint64_t follow_chosen_ = 0; // jump_to_train's, while followed
    std::size_t spawned_ = 0;
    std::uint32_t numbered_trains_ = 0; // RTS's train counter for car numbers
    void number_cars(Unit& unit);
    float overspeed_time_ = 0.0f;
    bool car_info_ = false;
    // The car view (F3) and the camera the engineer keeps meanwhile. `car`
    // is a car clicked in the free camera; F3 then returns to the cab.
    enum class CarView : std::uint8_t { off, head, tail, car };
    CarView car_view_ = CarView::off;
    std::size_t car_view_car_ = 0;
    bool car_view_tail_first_ = false; // F3 starts at the last car: the player sits nearer it
    ViewerCamera person_camera_{};
    // Each car's view as it was left (by Car::key): the angle from the
    // car's heading, so the same side of it is seen again.
    struct CarViewMemory {
        float yaw_from_heading{};
        float pitch{};
        float distance{};
        float zoom = 1.0f;
    };
    std::unordered_map<std::uint32_t, CarViewMemory> car_view_memory_;
    bool car_info_overall_ = false;
    bool car_info_shown_once_ = false; // --capture-car-info opened it
    std::size_t car_page_ = 0;
    float car_table_width_ = 0.0f; // the page's widest row, as last drawn: the window scrolls to its end
    static constexpr std::size_t car_page_size = 15;
    bool limits_panel_ = false;
    bool stations_panel_ = false;
    // The profile strip (Ctrl+F4): built again every second, or when its
    // span or shift goes past what was built.
    std::optional<bool> profile_strip_on_;
    bool profile_strip_extended_ = false; // Ctrl+F4's second press
    void load_profile_strip_mode();
    std::optional<bool> drive_panel_on_; // F4, remembered
    std::unique_ptr<ProfileStrip> profile_strip_;
    simulation::TrackProfile profile_;
    std::vector<simulation::TrackProfileElement> profile_elements_; // the track's own (TrackProfile::elements)
    std::vector<ProfileMark> profile_marks_;
    double profile_built_at_ = -1e9;               // ImGui's time
    double profile_left_ = 0.0, profile_right_ = 0.0; // the way built, m from the leading end
    std::uint64_t profile_train_ = 0;
    float hud_top_ = 0.0f; // px the panels keep below (the profile strip's)
    void draw_profile_strip(const Unit& unit);
    std::function<std::string(std::uint32_t)> signal_names_;
    std::function<void()> signal_report_; // the F4 card's button; empty: none
    std::function<void(std::span<const simulation::Train* const>)> signal_intake_;
    bool service_marks_ = false;       // F6 shows the "%n ..." marks too (remembered as f6_service_marks)
    bool service_marks_loaded_ = false;
    // A HUD panel the user can drag: where its pivot corner sits, as a
    // fraction of the display (it keeps its place when the window is
    // resized), remembered in viewer_state.ini.
    struct HudPanel {
        const char* key;
        float x = 0.0f;
        float y = 0.0f;
        float pivot_x = 0.0f; // 0: anchored by the left edge, 1: by the right one
        bool loaded = false;
        bool dragging = false;
        // The plate's state for this frame: its style is pushed around the
        // window and the plate itself is drawn behind the content.
        bool plate = false;
        bool font = false;
        float plate_alpha = 1.0f;
    };
    HudPanel car_info_place_{.key = "hud_car_info"};
    HudPanel limits_place_{.key = "hud_limits", .pivot_x = 1.0f};
    HudPanel stations_place_{.key = "hud_stations", .pivot_x = 1.0f};
    HudPanel drive_place_{.key = "hud_drive", .pivot_x = 1.0f};
    // Starts a panel window at its place; false when it is not drawn.
    // `bg_alpha` is the plate's opacity, 0: the panel draws its own plate
    // (the driver's summary). A non-zero `fixed_width`/`fixed_height` pins
    // the window (the car pages: their columns must not resize it).
    bool begin_panel(const char* id, HudPanel& place, float default_x, float default_y, float bg_alpha = 1.0f,
                     float fixed_width = 0.0f, float fixed_height = 0.0f);
    void end_panel(HudPanel& place);
    // F5's cars as a window of its own (testers 2026-12-22): resized by hand,
    // collapsed by its title to a strip as wide as the title and opened again
    // at its size (ui::narrow_collapsed_windows); ImGui keeps both. False:
    // collapsed, nothing to draw. Its close button hides it.
    bool begin_cars_window(float default_x, float default_y);
    void end_cars_window();
    bool cars_window_kept_ = true;
    std::shared_ptr<simulation::DriverHandles> driver_;
    // The player's train runs locomotive DLLs (legacy_cab.hpp).
    std::unique_ptr<LegacyCab> legacy_;
    std::string legacy_status_;
    void attach_legacy();
    // The driven train's engine with a native plugin (EngExtended
    // ORTSTrainPlugin): its controller and its cab state.
    void attach_native();
    // The engineer walked into another engine's cab (RTS 0x435654 ->
    // 0x436734): it becomes the player's (the DLLs' ChangeLoco, the keyboard
    // driver's master).
    void change_cab(std::size_t car);
    // openRTS's default logic for the driven train without a DLL: horn,
    // bell, sander, pantographs, doors (SceneInput keys).
    void apply_default_systems(const SceneInput& input);
    void update_pantographs(float elapsed);
    void update_exterior_doors(float elapsed);
    // A car of the driven train turned against the cab the engineer drives
    // from: its GlobalID 1 / 2 doors swapped for the Y / U keys' sides.
    [[nodiscard]] bool door_side_turned(const Car& car) const;
    // Each train's line voltage at its electric engines, before the step.
    void feed_line();
    // The signals and limits ahead for the DLLs, before their step.
    void feed_world(const Unit& unit);
    // The next signal's aspect (the cab's locomotive signal lights without a DLL).
    [[nodiscard]] std::uint32_t signal_aspect(const Unit& unit) const;
    // The code in the rails under a train's ends (set_rail_codes), the metres to a border less what it has run since.
    [[nodiscard]] simulation::RailCodes rail_codes(const Unit& unit) const;
    void update_engineer(const SceneInput& input, ViewerCamera& camera, float elapsed, renderer::ModelLibrary& library);
    // The engineer outside: what is around him this frame.
    void gather_walk_world(const glm::vec3& around, renderer::ModelLibrary& library);
    [[nodiscard]] std::optional<float> walk_floor(const glm::vec3& at) const;
    [[nodiscard]] std::optional<float> walk_over(const glm::vec3& at) const; // the platform he was put inside
    [[nodiscard]] bool walk_blocked(const glm::vec3& from, const glm::vec3& to) const;
    // A car by its key: (unit, car).
    [[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>> find_car(std::uint32_t key) const;
    // A joint just uncoupled by hand (the car menu): its couplers stay open,
    // so the parts only push, till they are more than 2 m apart; then they
    // close and couple again when run together (testers 2026-11-21: a cut
    // coupled again at once as the parts touched, five times running).
    // `behind` 0: one side only, `ahead`'s train end `end` (1 its front, 2
    // its rear): a part that came from another computer with that end held
    // open by the cut there (watch_open_ends); it closes once no train's end
    // is within 2 m of it.
    struct PartedJoint {
        std::uint32_t ahead{}, behind{}; // the cars' keys
        std::uint8_t end = 0;
    };
    std::vector<PartedJoint> parted_;
    // By car key: its DLL's state when its cars were cut off the train
    // whose DLLs run (split); own_state gives it for a train not running
    // them (the part given back at a network cut carried none: its
    // player's engine went on from a stale state, testers 2026-12-07).
    std::map<std::uint32_t, std::vector<std::uint8_t>> parted_dlls_;
    std::map<std::uint64_t, PushOut> pushes_; // take_pushes
    void step_parted();
    // Car i of unit u's outside as the engineer walks it this frame (none:
    // nothing to walk on, or not placed).
    [[nodiscard]] std::optional<CarOutside> car_outside(std::size_t u, std::size_t i, bool with_cab = true);
    // The cab view of car i of unit u: his own, the one he visits, or one
    // kept (made when `create`).
    CabView* car_cab(std::size_t u, std::size_t i, bool create);
    // Makes car `car`'s cab (of the driven train) the engineer's, as walking
    // up to it (the one he leaves kept): the cab, or null.
    CabView* take_engineer_cab(std::size_t car);
    // What the engineer did that the scene carries out (Engineer::Event).
    void carry_out(const Engineer::Event& event);
    // On foot on the ground: the nearest ladder of a car in reach (unit, car,
    // ladder, distance).
    struct LadderTarget {
        std::size_t unit{}, car{}, ladder{};
        float distance{};
    };
    [[nodiscard]] std::optional<LadderTarget> ladder_target(const glm::vec3& eye, const glm::vec3& forward);
    void post_cab_sounds();
    void update_aux_sounds(Unit& unit, std::size_t u, std::size_t i, const audio::SoundInputs& exterior, float elapsed,
                           const ViewerCamera& camera, audio::AudioEngine& sound);
    void update_cab_sound(Unit& unit, std::size_t u, std::size_t i, const audio::SoundInputs& exterior, float elapsed,
                          const ViewerCamera& camera, audio::AudioEngine& sound);
    struct BodyPose {
        glm::mat4 transform{1.0f};
        Pose here;
        float heading{};
        // The body's move on its springs in the shape's space (transform =
        // the rest pose times it): the bogies and wheels take it back to
        // stay on the rails.
        glm::mat4 motion{1.0f};
    };
    // A body on its springs: shifted (lateral, up, along the train front, m)
    // and turned (roll, pitch, yaw, rad; CarState::body, body_turn).
    struct BodyOffset {
        glm::vec3 shift{0.0f};
        glm::vec3 turn{0.0f};
    };
    // Where car `i`'s body is drawn this frame (interpolated, swaying, tipped).
    // `sway` off: on its springs at rest (the cab the player is in: RTS sways
    // the camera instead, 0x424488).
    [[nodiscard]] std::optional<BodyPose> body_pose(const Unit& unit, std::size_t i, bool sway = true) const;
    // Where the cab's keys are worked from, in the cab's coordinates: `eye`
    // (the camera, scene) while he looks from the cab, else his place in it
    // (Engineer::eye_in; the car view, the free camera). None: no 3-D cab.
    [[nodiscard]] std::optional<glm::vec3> eye_in_cab(const glm::vec3& eye) const;
    // The first chair of the driven cab's leading desk (0 without one).
    [[nodiscard]] std::size_t leading_chair() const;
    // The body's offset on its springs in the scene (times the sway slider).
    // A car's body on its springs, between the last two steps (render time).
    [[nodiscard]] BodyOffset body_sway(const Unit& unit, std::size_t i) const;
    // Where the body's move carries the point `eye` (scene) of car `i`: the
    // cab camera, the cab itself drawn at rest (RTS 0x424488).
    [[nodiscard]] glm::vec3 sway_offset(const Unit& unit, std::size_t i, const glm::vec3& eye) const;
    // How much of the body's move carries the cab camera: RTS's model moves
    // it by the offsets times engineer.Mass / 180 (0x4F5B34: 0.0111 * mass *
    // 0.5; config.ini, 90 by default: 0.5, the installations' 65: 0.36);
    // openRTS's body carries the eye whole.
    [[nodiscard]] float cab_sway_share(const Unit& unit) const;
    // The driver's head in car `i` (head_motion.hpp, the setting
    // head_motion()): one frame of it, its nod, tilt and shift on `camera`.
    void move_head(const Unit& unit, std::size_t i, float elapsed, ViewerCamera& camera);
    HeadMotion head_{};
    std::uint32_t head_car_{}; // Car::key of the car it rides
    // The 3-D cab (cab_view.hpp) of car cab_car_ of the driven train.
    std::unique_ptr<CabView> cab_;
    std::size_t cab_car_ = SIZE_MAX;
    bool cab_requested_ = false;
    std::future<renderer::StreamedModelAsset> cab_loading_;
    // The player on foot: in a cab chair, walking about the cab, outside.
    Engineer engineer_;
    std::size_t engineer_car_ = SIZE_MAX;  // the car he is in (or got off)
    bool put_at_desk_ = false;             // put by the cab's chair (set_engineer), not walked in since (active_cab_rear)
    // That car's cab when it is not cab_car_ (he walked into the next section).
    std::unique_ptr<CabView> visit_cab_;
    // Where the listener is in the engineer's cab or salon (its shape
    // coordinates) and which room that is, for the sounds this frame.
    // The route database's signal units on the TDB signal items as RTS
    // hangs them (RTSSignalData for the DLLs' ALSN), read aside once.
    struct SignalUnits {
        formats::RouteDatabase database;
        std::vector<std::int32_t> item_unit; // by TDB item, -1 none
    };
    std::shared_future<std::shared_ptr<const SignalUnits>> signal_units_;
    [[nodiscard]] const SignalUnits* signal_units();
    // openRTS's КЛУБ's electronic map (simulation/electronic_map.hpp) from
    // the route database's station tracks, made aside once the database
    // and the signals are there; the Train window's "ЭК" turns it off.
    std::shared_future<std::shared_ptr<const simulation::ElectronicMap>> electronic_map_;
    [[nodiscard]] const simulation::ElectronicMap* electronic_map();
    bool klub_map_ = true;
    // The КЛУБ's next object line: platforms, crossings, limits and (by the
    // map) switches in place of the target signal; off by default, the target only
    // (the testers, 2026-11-21: checking the ЭК). Remembered as klub_objects.
    bool klub_objects_ = false;
    void load_brake_choices();
    // How far the item list's walks went and the coordinate: the DLL
    // driver's route feed (trainplugin::DllWorldFeed).
    const CabView* listener_cab_ = nullptr;
    glm::vec3 listener_local_{};
    int listener_room_ = audio::InteriorAcoustics::outside;
    int traced_room_ = -2; // OPENRTS_SOUND_TRACE: the room last logged
    float outside_gain_ = 1.0f;
    std::vector<audio::SoundSourceLevel> source_levels_; // the cab script's SoundSources as heard
    bool visit_requested_ = false;
    std::future<renderer::StreamedModelAsset> visit_loading_;
    std::optional<CabView::Picked> hovered_; // the control under the mouse
    // A door under the mouse (openRTS): where the ray met it (scene) and
    // what a click does, for its label.
    struct DoorHover {
        glm::vec3 at{};
        std::string text;
    };
    std::optional<DoorHover> door_hover_;
    // A car shape's surfaces and matrices (its doors under the mouse), read aside.
    struct CarMeshData {
        CabCollision mesh;
        assets::Model rig; // matrices, hierarchy, animations (no vertices)
    };
    struct CarMesh {
        std::future<std::shared_ptr<const CarMeshData>> loading;
        std::shared_ptr<const CarMeshData> data;
    };
    std::unordered_map<std::string, CarMesh> car_meshes_; // by shape path
    [[nodiscard]] const CarMeshData* car_mesh(const core::VirtualPath& shape);
    bool keys_were_live_ = true;             // cab_keys_live() the last frame
    glm::vec2 drag_cursor_{};                // where the cursor was when a dragged control last moved
    std::vector<ScreenBatch> screen_batches_; // this frame's cab screens, scene coordinates
    std::vector<SceneDisplay> scene_displays_; // this frame's displays on triangles, scene coordinates
    bool display_pressed_ = false;             // the mouse pressed on a display's button, not let go yet
    // The next station for the displays (Station), each train's, looked up
    // once a second.
    struct DisplayStation {
        double at = -1e9; // s of the steady clock when looked up
        std::string name;
        double distance = 0.0;
    };
    std::unordered_map<const void*, DisplayStation> display_stations_;
    std::vector<ScreenPlane> screen_planes_;  // their screens, scene coordinates
    // The САВПЭ's display in a car's cab (USAVP_DISP of its .eng's
    // AuxLibrary), whichever drives it, openRTS's or the installed one; none:
    // no САВПЭ there. Kept for the car it was looked for last.
    [[nodiscard]] std::optional<std::uint32_t> savpe_display(std::uint32_t car_key, const formats::WagonDefinition& definition);
    std::uint32_t savpe_display_car_ = 0;
    std::optional<std::uint32_t> savpe_display_;
    std::vector<renderer::MovingCar> drawn_cars_; // this frame's cars as drawn (drawn_cars())
    // The cars' side mirrors, by the shape and what the car's companion says
    // of them (its marks are found in the shape read again, on a worker).
    struct CarMirrors {
        std::vector<assets::MirrorFace> faces;
        std::vector<std::int32_t> others; // the nodes drawn that are no mirror's own part
        std::future<std::vector<assets::MirrorFace>> marked;
    };
    [[nodiscard]] const CarMirrors* mirrors_of(const formats::WagonDefinition* definition, const core::VirtualPath& shape,
                                               const renderer::RenderModel& model);
    std::unordered_map<std::string, CarMirrors> car_mirrors_;
    bool side_mirrors_on_ = false;
    struct MirrorCar {
        std::size_t unit{}, car{};
        std::uint32_t key{};
    };
    std::vector<MirrorCar> mirror_cars_; // the cars with mirrors in the last submitted frame
    // The cab shape's placement in the last submitted frame: the mouse ray and
    // the captions use it with that frame's camera, so they keep still on the move.
    std::optional<glm::mat4> cab_to_scene_;
    std::optional<renderer::ShadowFocus> cab_focus_;
    std::optional<renderer::LightShaftRoom> cab_room_;
    // Where that sphere sits in the cab (cab coordinates) and for which cab:
    // it follows the eye only when he has moved a metre from it, so the
    // body's sway does not shake the map.
    std::optional<glm::vec3> cab_focus_anchor_;
    const void* cab_focus_cab_ = nullptr;
    double day_time_ = 12.0 * 3600.0;
    std::vector<LightGlow> light_glows_;
    std::vector<renderer::ModelExtraLight> light_beams_;
    std::vector<renderer::ModelExtraLight> interior_lights_;
    // openRTS: through an open passage door of the car he is in, the next
    // car's salon or cab (its cab view, kept) instead of its outside: drawn
    // through the doorway (ModelPortal) only, its outside everywhere else.
    bool neighbour_rooms_ = true;
    bool neighbour_rooms_shut_ = false; // ... and through a shut door's glass (off by default)
    struct NeighbourRoom {
        std::size_t car{};    // in units_.front()
        std::size_t portal{}; // in portals_
    };
    std::vector<NeighbourRoom> neighbour_rooms_now_; // with an open door this frame
    std::vector<std::uint32_t> neighbour_room_keys_; // every next car's at a passage door: loaded
    std::vector<renderer::ModelPortal> portals_;
    glm::vec3 portal_eye_{}; // the eye they were made for (the report's check)
    std::optional<glm::vec3> look_once_; // a test's turn of his head (world direction)
    int door_pick_stage_ = 0;            // OPENRTS_DOOR_PICK: 0 closed, 1 opening, 2 done
    float door_pick_time_ = 0.0f;
    std::unordered_map<std::uint32_t, std::vector<float>> neighbour_lamp_levels_; // by car key
    struct RoomLoad {
        bool requested = false;
        std::future<renderer::StreamedModelAsset> loading;
    };
    std::unordered_map<std::uint32_t, RoomLoad> room_loads_; // by car key
    // The next cars' rooms, their doors to his car with his, the doorways.
    // Drawn only while the doorway is in view (`eye`, look_).
    void update_neighbour_rooms(float elapsed, const glm::vec3& eye);
    // Textures the cabs' TextureChanges draw, held while the train is here.
    std::map<std::string, std::shared_ptr<const renderer::GpuTexture>> cab_textures_;
    std::size_t cab_texture_changes_ = 0; // drawn in the cab this frame (the capture's report)
    std::vector<float> lamp_level_; // the engineer's cab or salon, by lamp (LightFade)
    void update_lights(float elapsed, const glm::vec3& eye, renderer::ModelLibrary& library);
    bool night_ = false;
    bool keyboard_ = true; // the game has the keyboard (SceneInput::keyboard)
    std::vector<std::uint8_t> pad_keys_; // the gamepad's keys held (SceneInput::pad_keys)
    float world_lit_ = 1.0f;
    std::uint8_t weather_ = 0;
    std::uint8_t season_ = 1;  // 0 spring, 1 summer, 2 autumn, 3 winter
    // The tape: the car it rolls on (Car::key), found again each step; the
    // distance to the last signal seen (RTS keeps it when none is ahead).
    simulation::TapeRecorder tape_;
    std::uint32_t tape_car_key_{};
    float tape_signal_distance_{};
    // The registration cassette recorder. Its file goes to DTRE_TAPES in the
    // game root; a key comes from OPENRTS_CASSETTE_KEY or cassette.key.
    simulation::CassetteRecorder cassette_recorder_;
    bool cassette_inserted_{};
    std::uint32_t cassette_car_key_{};
    std::filesystem::path cassette_path_;
    std::string cassette_last_error_;
    double cassette_clock_s_{};
    double cassette_signal_due_s_{};
    double cassette_max_speed_kmh_{};
    double cassette_distance_m_{};
    double cassette_start_travelled_{};
    [[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>> cassette_car() const;
    bool start_cassette(std::size_t u, std::size_t i);
    void stop_cassette();
    void update_cassette();
    void fill_cassette_snapshot(simulation::CassetteSnapshot& snapshot, std::size_t u, std::size_t i);
    double tape_way_{};              // m gone since it started
    bool tape_kept_ = false;         // started by keep_tape
    double tape_left_{};             // s its train has not been his
    std::uint32_t tape_declined_{};  // the engine whose tape was stopped: none by itself
    std::vector<TapeDone> tapes_done_;
    void tape_ended(bool by_hand);
    // The unit and car the tape rolls on, if they are still in the game.
    [[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>> tape_car() const;
    // The car he drives in the driven unit (SIZE_MAX: none).
    [[nodiscard]] std::size_t driven_car() const;
    // The equalising reservoir of car i of unit u: its DLL's Engine::UR, or
    // the keyboard driver's; none when it has neither.
    [[nodiscard]] std::optional<float> equalising_of(std::size_t u, std::size_t i) const;
    bool start_tape(std::size_t unit, std::size_t car);
    void stop_tape(const char* why = nullptr);
    void update_tape();
    // The emergency accelerators fired by the pipe's fall (the passenger
    // train's check from the tail, testers' note 2026-12-06): gathered for
    // every train, said in the log once none has fired for 3 s, when an end
    // of the train's pipe was open (the check; not after VI or a break).
    void report_accelerators();
    struct FiredAccelerators {
        std::uint64_t train{};
        std::vector<std::size_t> cars;
        double quiet = 0.0;
        bool end_open = false;
    };
    std::vector<FiredAccelerators> accelerators_fired_;
    // A DLL's RTSSetIntegerG(7) from the last step.
    void take_dll_tape();
    [[nodiscard]] simulation::TapeRecord tape_record(std::size_t unit, std::size_t car);
    // The pantographs up on car `i` of unit `u` (bit n-1: pantograph n), as
    // the line reads them (feed_line).
    [[nodiscard]] std::uint8_t pantographs_up(std::size_t u, std::size_t i) const;
    // A car's name for the player: its LocomotiveSeries (else its file) and
    // RTS number.
    [[nodiscard]] std::string car_label(const Car& car) const;
    float frame_elapsed_{};
    // Cab keys held down work again once per KeyDelay (RTS 0x414340).
    KeyRepeat cab_key_repeat_;
    double key_clock_ = 0.0; // s of frames, for the key delay
    // The driven train without a DLL: openRTS's default systems.
    bool horn_ = false;
    bool bell_ = false;
    bool pantographs_down_ = false;      // P: the driver lowered them
    std::array<bool, 2> doors_open_{};    // [0] right (GlobalID 1), [1] left (GlobalID 2)
    // The native plugin of the driven train (attach_native).
    std::shared_ptr<trainplugin::NativeLocomotive> native_;
    std::vector<std::uint32_t> native_touched_; // by switch: moved by the mouse and the keys (NativeHands)
    std::size_t native_car_ = SIZE_MAX;
    dllhost::CarOutput native_output_;    // its cab as the 3-D cab draws it
    struct NativeBinding {
        std::uint32_t id{};
        int key{};
        bool shift = false, ctrl = false;
        int direction{};
    };
    std::vector<NativeBinding> native_bindings_;
    std::map<std::uint32_t, bool> native_going_down_;
    void native_operate(std::uint32_t id, int direction);
    // A Luau plugin failed: the keyboard drives its car from then.
    void drop_failed_native();
    void spin_slipping_wheels(float elapsed);
    // The cab state the 3-D cab of car `car` shows: a DLL's or the native plugin's.
    [[nodiscard]] const dllhost::CarOutput* cab_state(std::size_t car) const;
    [[nodiscard]] const dllhost::CarOutput* cab_state_base(std::size_t car) const; // before openRTS's САВПЭ screen
    // What lights and textures car `car`'s interior: its DLL's output, or for
    // a helper the engineer's.
    [[nodiscard]] const dllhost::CarOutput* interior_output(std::size_t car) const;
    // The train the player is aboard as its driver or a helper.
    [[nodiscard]] bool aboard(const Unit& unit, std::size_t u) const noexcept;
    // The mixer's category of a train's sounds: its own while he drives or
    // helps on it, else another train's.
    [[nodiscard]] audio::SoundCategory sound_category(const Unit& unit, std::size_t u) const noexcept;
    std::uint64_t helping_ = 0;                                // the train he helps on (TrainView id), 0 none
    bool helping_owner_ = false;                               // at its controls as an owner of it
    bool helping_by_server_ = false;                           // the server runs it: he is its engineer
    std::uint64_t helper_own_ = 0;                             // his own driven train before, to drive again after
    std::map<std::size_t, dllhost::CarOutput> helper_outputs_; // the engineer's cabs, by car
    std::map<std::size_t, dllhost::CarOutput> helper_shown_;   // as drawn: switch frames and gauges eased towards them
    // The hand shown at once (docs/net-protocol-v2.md, step 3; 2026-12-25):
    // a switch the engineer of a train the server runs moved is where his
    // hand put it (`state`), its node moving there as the DLL host moves it
    // (the .sd's AnimTime), from `since` until the server's cab shows it
    // there or `until` is past (its DLL refused, or something else moved
    // it): then the server's again. `theirs`: the server's SetState as last
    // heard, put back when the hand's is given up. By car and switch.
    struct HelperPredicted {
        std::uint32_t state{}, theirs{};
        double since{}, until{};
    };
    std::map<std::pair<std::size_t, std::uint32_t>, HelperPredicted> helper_predicted_;
    float helper_link_ = 0.0f; // set_helper_link
    [[nodiscard]] bool helper_predicts() const noexcept;
    [[nodiscard]] float helper_hold() const noexcept;
    [[nodiscard]] const formats::CabSwitch* helper_switch_spec(std::size_t car, std::uint32_t id) const;
    void helper_hand_shown(std::size_t car, std::uint32_t id, std::uint32_t state);
    std::unique_ptr<LegacyCab> helper_cab_;                    // the helper's hands on them
    bool helper_enter_pending_ = false;                        // into the engineer's cab once it loads
    std::vector<HelperHand> helper_hands_;
    // Double traction: the host's attached guest group, or the guest's own
    // control block (guest_mode_). The keys are the group's cars.
    std::shared_ptr<simulation::DriverHandles> guest_driver_;
    std::vector<std::uint32_t> guest_keys_;
    bool guest_mode_ = false;
    // The engineer's: the cab triggers for his helpers since the last
    // stream, by car, while one watches it (helper_clock_).
    std::map<std::size_t, std::vector<std::uint16_t>> helper_triggers_;
    // And the AuxLibraries' (Usavp.sms: the САВПЭ's voice, Brakes.sms), by
    // car, by library (2026-11-29: a helper heard no САВПЭ).
    std::map<std::size_t, std::vector<std::vector<std::uint16_t>>> helper_aux_triggers_;
    std::map<std::size_t, double> helper_watched_until_;
    double helper_clock_ = 0.0;
    TrainDisplays* displays_ = nullptr; // set_displays
    double display_clock_ = 0.0;        // set_display_clock, s
    // A coupling being fixed (the car menu's "Fix coupling", RTS 0x463F84
    // id 17: 120 s, 0x424488 counts it down).
    struct Repair {
        std::uint64_t train{};
        std::size_t car{};
        bool front = true;
        float left{};
    };
    std::optional<Repair> repair_;
    // The pipe's continuity check (testers 2026-12-04; Инструкция 808-2022
    // ПКБ ЦВ, приложение К gives 8-10 s; testers 2026-12-05: 10 s): from the
    // Train window or the car menu, the free end's cock shut again when the
    // time is up.
    struct EndCockTest {
        std::uint64_t train{};
        std::size_t car{};
        bool front = true;
        float left{};
    };
    static constexpr float end_cock_test_time = simulation::end_cock_test_seconds; // s (the server's too)
    std::vector<EndCockTest> end_cock_tests_;
    void step_end_cock_tests(float elapsed);
    // The free end's cock opened for the continuity check (the car menu's item 18
    // or the Train window's button), sent to the others in a network game.
    void start_end_cock_test(std::uint64_t train, std::size_t car, bool front);
    void draw_end_cock_test(const simulation::Train& train, std::size_t driven);
    // Where the cars go to be worked: looked over each second.
    CarWorks car_works_;
    void tend_car_works(float elapsed);
    [[nodiscard]] static std::vector<industry::Destinations::Car> work_cars(const Unit& unit);
    std::vector<std::pair<std::uint32_t, std::string>> preview_destinations_; // a placement's, by car key: given when it is put down
    // The car menu's "Cargo information" (RTS 0x502680: a message for 30 s).
    std::string cargo_text_;
    float cargo_time_{};
    std::uint32_t cargo_car_{};         // whose
    bool cargo_choice_open_ = false;    // the list of places over it
    std::vector<CarWorks::Choice> cargo_choices_; // as that list opened
    bool cargo_whole_train_ = false;    // the place chosen for every car of its train
    void draw_cargo_destination();      // in that window: where it goes, another place by hand
    [[nodiscard]] std::vector<std::string> cars_going_lines(const Unit& unit) const; // by place, the most cars first
    [[nodiscard]] CabView* engineer_cab() noexcept { return engineer_car_ == cab_car_ ? cab_.get() : visit_cab_.get(); }
    [[nodiscard]] const CabView* engineer_cab() const noexcept {
        return engineer_car_ == cab_car_ ? cab_.get() : visit_cab_.get();
    }
    void set_engineer(bool on);
    // Through door `door` of his cab into the car coupled at that end.
    void pass_to_next_car(std::size_t door);
    bool engineer_configured_ = false;
    std::string rts_config_; // RTS's config.ini text (set_rts_config)
    // Its numbers asked for every frame, read from it once.
    float rts_key_delay_ = 0.6f;      // KeyDelay, s
    float rts_lamp_limit_ = 64.0f;    // Shader.NumLightsInt
    float rts_engineer_mass_ = 90.0f; // engineer.Mass, kg
    std::filesystem::path install_root_; // set_install_root
    // openRTS's stock rules in Luau (TRAINS/OPENRTS/STOCK), read once.
    mutable std::shared_ptr<simulation::StockRules> stock_rules_;
    [[nodiscard]] formats::WagonRules stock_rules() const;
    // A car's file as every car here is made from it: with the stock rules
    // and the editor's companion, if it has one.
    [[nodiscard]] formats::WagonDefinition read_wagon(const std::string& folder, const std::string& name, bool engine) const;
    [[nodiscard]] const std::string* editor_companion(const std::string& folder, const std::string& name, bool engine) const;
    std::map<std::string, std::string> editor_companions_; // set_car_companions, by the paths' keys
    core::VirtualPath editor_route_;
    // The car menu's distributor for car `car`'s type: kept in the edits mod
    // (formats::wagon_override_path) and given to every car of that type now.
    void choose_distributor(const Car& car, formats::BrakeDistributor distributor);
    // The car menu's "on every car of the train": car `car`'s distributor
    // for every car type of `unit` but the locomotives', kept the same way.
    void choose_distributor_for_train(const Unit& unit, const Car& car);
    // Writes the companion of `car`'s type and gives it to its cars; how many
    // cars took it; `listed` when the mod was added to openrts.ini.
    std::size_t keep_distributor(const Car& car, formats::BrakeDistributor distributor, bool& listed, std::string& error);
    // The car menu's 418 for locomotive `car`'s type (none: as its
    // distributor gives), kept and given the same way.
    void choose_sensor418(const Car& car, std::optional<bool> fitted);
    // The companion of `car`'s type through `edit`, then `apply` on the
    // definition of every car of that type; how many cars.
    std::size_t keep_in_companion(const Car& car, const std::function<std::string(std::string_view)>& edit,
                                  const std::function<void(formats::WagonDefinition&)>& apply, bool& listed, std::string& error);
    glm::vec3 look_{0.0f, 0.0f, 1.0f}; // the camera's direction, for the cab labels
    // The frame's view this frame (the window's, from ViewerCamera): the
    // aspect and the vertical field of view drawn, radians. The wheel on a
    // screen fits it into the frame with them (cab_screen_focus).
    float frame_aspect_ = 16.0f / 9.0f;
    float frame_fov_ = 0.85f;
    // Outside he collides with the world's objects and stands on them
    // (platforms, ballast, bridges), or only with the ground and the trains.
    bool walk_objects_ = true;
    std::set<std::tuple<std::int32_t, std::int32_t, std::uint32_t>> collision_off_; // world objects without collision (tile, UiD)
    // A short note on the screen (the panel may be hidden): a hotkey's, a
    // meeting's; until then (ImGui time).
    std::string screen_note_;
    double screen_note_until_ = -1.0;
    // The last meeting note written to the log, and when (ImGui time).
    std::string met_logged_;
    double met_logged_at_ = -1.0;
    struct WalkMesh {
        std::future<std::shared_ptr<CabCollision>> loading;
        std::shared_ptr<CabCollision> mesh; // null while loading or when it does not read
    };
    std::unordered_map<std::string, WalkMesh> walk_meshes_; // by shape path
    struct WalkObject {
        const CabCollision* mesh{};
        glm::mat4 transform{1.0f}, inverse{1.0f};
    };
    std::vector<WalkObject> walk_objects_near_;
    struct WalkBox { // a car body: |x| < half_width, |z| < half_length, 0 < y < height (car coordinates)
        glm::mat4 inverse{1.0f};
        float half_width{}, half_length{}, height{};
    };
    std::vector<WalkBox> walk_cars_;
    // The world's objects' ESD_Complex / ESD_Bounding_Box boxes (RTS walks
    // the ground among them, 0x4322F0): read from each shape's .sd once.
    std::unordered_map<std::string, std::shared_ptr<const std::vector<formats::WalkBox>>> walk_boxes_; // by shape path
    std::vector<PlacedBoxes> walk_boxes_near_;
    // The library's models of the objects gather_walk_world goes over, each
    // shape's looked up once a call (StreamedInstance::shape): an object's own
    // lookup hashes its path, thousands of them every frame on his feet.
    std::vector<renderer::RenderModel*> walk_models_;
    std::vector<char> walk_models_known_;
    // On a car's outside (Engineer::Mode::on_car): that car, by its key.
    std::optional<std::uint32_t> outside_car_;
    double accumulator_{};
    int pace_ = 1;
    double time_ahead_ = 0.0;
    bool ran_ = false;
    std::uint64_t steps_{}; // steps taken (step_time)
    bool follow_ = true;
    bool free_after_look_ = false; // look_once_then_free
    std::size_t joints_ = 0, junctions_ = 0, coupler_breaks_ = 0, derailments_ = 0;
    std::vector<CouplerJerk> coupler_jerks_; // since the last take_coupler_jerks (`at` set there)
    bool end_of_track_ = false;
    std::unique_ptr<audio::SoundBank> bank_;
    // openRTS's own braking sound (train_extra_sounds.hpp), and which scripts
    // have a squeal of their own.
    // rain_glass: the cab whose glass it is, and when each cell of its
    // wipers' glass was last wiped.
    const CabView* rain_cab_ = nullptr;
    float rain_flow_ = 0.0f, rain_flow_time_ = 0.0f;
    glm::vec2 rain_side_{0.0f};
    float snow_flow_ = 0.0f; // the snow's run on the glass (rain_glass)
    glm::vec2 snow_side_{0.0f};
    float cab_frost_ = 0.0f;   // ice on the cab's glass, grown and melted
    double frost_time_ = 0.0;
    std::vector<glm::vec3> rain_prev_; // the blades' corners last frame
    float rain_front_ = 1.0f;
    bool rain_has_grid_ = false;
    std::array<float, renderer::rain_grid_columns * renderer::rain_grid_rows> rain_wiped_{};
    std::unique_ptr<TrainExtraSounds> extra_sounds_;
    std::unordered_map<const formats::SoundScript*, bool> script_squeals_;
    [[nodiscard]] bool script_squeals(const formats::SoundScript* script);
    [[nodiscard]] static std::shared_ptr<const formats::SoundScript> epk_alert_script(const formats::SoundScript& script);
    void update_extra_sounds(float elapsed, const ViewerCamera& camera, audio::AudioEngine& sound);
    // openRTS's САВПЭ (docs/savpe.md, stage 2) on the driven train with an
    // installed САВПЭ left unloaded (own_savpe_) or kept for its ИТП
    // (LegacyCab::savpe_beside): its announcements.
    // For coaches behind a locomotive without a САВПЭ: their timetable alone.
    void update_savpe(float elapsed, audio::AudioEngine* sound);
    // The driven train is coaches behind a locomotive (tape::hauled_passenger).
    [[nodiscard]] bool hauled_passenger() const;
    std::unique_ptr<SavpeVoice> savpe_;
    std::uint64_t savpe_no_route_told_{}; // the train "no path: no stops" was told for
    bool savpe_place_lost_ = false;       // "the train's place on its path not known" told, not yet found again
    // Off its path's track: its place counted on, found beside it (update_savpe).
    simulation::SavpeReckoning savpe_reckoning_;
    float savpe_beside_wait_ = 0.0f; // s till a place beside it is looked for again
    float savpe_platforms_wait_ = 0.0f; // s till the platforms ahead are (SavpeVoice::find_platforms)
    simulation::MilepostState savpe_milepost_; // the САВПЭ's own picket coordinate (without the DLLs')
    std::uint64_t savpe_milepost_train_{};     // the train it is for
    // The route of the path the driven train was put on (place_on_path):
    // the dispatcher follows no route for it, the САВПЭ does.
    std::unique_ptr<simulation::TrainRoute> placed_route_;
    std::string placed_path_; // its file
    // The route of the path a САВПЭ timetable taken by its number was made
    // on, for a train with no other (a network game: the server sends none).
    std::unique_ptr<simulation::TrainRoute> savpe_timetable_route_;
    std::string savpe_timetable_route_path_; // that path
    // Stage 3: its screen, lamp and keys on the cab car (savpe_car_) of the
    // driven train, from the cab's switches (their states' edges), drawn
    // over the unloaded Usavp.dll's (cab_state).
    void update_savpe_panel(float elapsed);
    // A cab whose informer has no screen of its own (LegacyConsist::
    // has_informer): the timetable taken by the number entered on the КЛУБ;
    // without one it says nothing.
    void update_informer();
    [[nodiscard]] std::size_t informer_car() const; // the cab it is in: the driven one
    bool informer_ = false;             // the driven cab has one
    std::uint64_t informer_train_ = 0;  // the train informer_number_ is of
    simulation::InformerNumber informer_number_;
    // Its button (simulation::informer_button), of the cab it was looked for
    // in: its ПУСК (simulation::savpe_keyed), as savpe_go_.
    void press_informer(std::size_t car);
    std::size_t informer_button_car_ = SIZE_MAX;
    int informer_button_ = -1;
    bool informer_held_ = false; // pressed last frame
    std::optional<simulation::SavpePanel> savpe_panel_;
    simulation::SavpeControls savpe_controls_;
    std::size_t savpe_car_ = SIZE_MAX;
    std::vector<std::uint8_t> savpe_keys_; // the keys held last frame
    // Its key beep (testers 2026-12-18: «нет звуков нажатия клавиш вообще»):
    // the library's SAVPE_PICK.wav (none: made), the presses this frame
    // while it has power, the beep playing.
    std::optional<core::VirtualPath> savpe_beep_path_;
    std::shared_ptr<const audio::AudioClip> savpe_beep_made_;
    int savpe_beeps_ = 0;
    audio::VoiceId savpe_beep_voice_{};
    // The cab's script's codes of that beep: a Usavp.dll kept for an ИТП
    // beeps on some keys itself, not heard twice (simulation::savpe_key_beep_codes).
    std::vector<std::uint32_t> savpe_beep_codes_;
    bool savpe_go_ = false; // ПУСК taken by the screen this frame, or an informer's button: the device's (SavpeVoice::go)
    mutable dllhost::CarOutput savpe_output_;
    // Stage 4: the timetable it goes by (made in the game, or taken by its
    // number on the keys), its maker's window.
    std::optional<simulation::SavpeTimetable> savpe_timetable_;
    std::uint64_t savpe_timetable_version_ = 0;
    bool savpe_chosen_ = false; // the train chosen on the САВПЭ's keys or by a timetable made: its welcome (SavpeDevice::chosen)
    std::uint64_t savpe_maker_train_ = 0; // the train the maker opened by itself for (the start menu's choice)
    SavpeMaker savpe_maker_;
    bool savpe_maker_remembered_ = false; // its settings read
    [[nodiscard]] std::filesystem::path savpe_timetables_file() const;
    void open_savpe_maker();
    void draw_savpe_maker();
    void take_savpe_train(std::uint32_t number);
    // The route's station base's names (its .rtsdb: simulation::savpe_mark_halts),
    // read once; none while it loads (`wait`: waited for).
    [[nodiscard]] const std::vector<std::string>* savpe_station_names(bool wait);
    std::optional<std::vector<std::string>> savpe_station_names_;
    // The timetable while driving (Ctrl+F11, the Train window's button).
    SavpeTimetableWindow savpe_window_;
    void draw_savpe_window();
    [[nodiscard]] SavpeTimetableWindow::Now savpe_window_now();
    std::uint64_t savpe_made_ = 0;                // each SavpeVoice made anew: the window's stops start over
    std::vector<std::uint8_t> savpe_window_station_; // its stops' kinds by the station base
    std::uint64_t savpe_window_station_made_ = ~std::uint64_t{0};
    bool savpe_window_remembered_ = false;        // its open state read back once
    std::uint64_t placed_train_{};
    // openRTS's arcs at the pantographs (pantograph_arcs.hpp): worked out
    // with the lights, their cracks played with the sounds.
    PantographArcs arcs_;
    std::vector<PantographArcs::Start> arc_sounds_;
    std::shared_ptr<const audio::AudioClip> arc_snap_, arc_buzz_ac_, arc_buzz_dc_;
    bool arc_clip_tried_ = false;
    std::unordered_map<std::uint64_t, audio::VoiceId> arc_voices_; // the buzzes burning, by arc
    std::vector<renderer::LightningStrip> arc_strips_;
    void update_arcs(float elapsed, const glm::vec3& eye, std::vector<renderer::ModelExtraLight>& lights, std::vector<float>& distances);
    void play_arcs(audio::AudioEngine& sound);
    // Wheel flats (ползуны): their knocks are real wheel-rail blows of the
    // RTS install (SOUND/ra_euro_joint*.wav, else mp_joint*.wav), one at
    // random each time, its pitch and loudness a little different.
    void play_wheel_flats(audio::AudioEngine& sound);
    std::vector<std::shared_ptr<const audio::AudioClip>> flat_clips_;
    bool flat_clips_tried_ = false;
    std::uint32_t flat_random_ = 0x9E3779B9u;
    [[nodiscard]] float flat_uniform(float low, float high);
    int substeps_ = 1;
    // The running resistance (simulation::ResistanceModel::ptr) and the
    // wheelsets' own slip (TrainSettings::axle_dynamics).
    mutable bool ptr_resistance_ = false;
    mutable bool axle_dynamics_ = false;
    // The RTS model with a distributor's stability (TrainSettings), remembered
    // as distributor_stability; read at the first train.
    mutable bool distributor_stability_ = false;
    mutable bool distributor_stability_loaded_ = false;
    // The air of trains with DLLs under the realistic air (trainplugin::DllAir:
    // 0 RTS's, 1 the DLL's valve, 2 openRTS's valve over Brakes.dll),
    // remembered as dll_air; read at the first update.
    int dll_air_ = 0;
    bool dll_air_loaded_ = false;
    // The Train window's "Brakes": Brakes.dll's (0) or openRTS's cab brake
    // devices (1); "Brake numbers": as Brakes.dll (0) or the books' (1)
    // (docs/brakes-dll-replacement.md). Remembered as own_brakes and
    // brake_numbers.
    int own_brakes_ = 0;
    int brake_numbers_ = 1;
    bool own_brakes_loaded_ = false;
    // The Train window's "КЛУБ": Brakes.dll's (0) or openRTS's (1)
    // (docs/brakes-dll-replacement.md, step 3); remembered as own_klub.
    int own_klub_ = 0;
    bool no_brakes_dll_ = false; // Brakes.dll not loaded where all of it is openRTS's (the next train)
    int own_savpe_ = 0;
    bool savpe_glow_ = true; // its screen's text blue-green with a glow (CabView::set_screen_glow), else as the cab's font
    mutable int passenger_gear_ = 0; // under openRTS's couplers: 0 the files' couplings, 1 Р-2П, 2 Р-5П
    mutable int own_couplers_ = 0;   // 1: openRTS's couplers (draft gears)
    mutable bool couplers_loaded_ = false; // the two above read (make_unit_from, before the first update)          // 1: openRTS's САВПЭ in place of Usavp.dll (the next train)
    bool dll_64_ = false;        // the DLLs' 64-bit builds where the train has them all (the next train)
    // Each engine's Brakes.dll parameters (trainplugin::brakes_parameters).
    mutable std::unordered_map<const formats::EngineDefinition*, trainplugin::BrakesParameters> brakes_parameters_;
    [[nodiscard]] const trainplugin::BrakesParameters& brakes_parameters_of(const formats::EngineDefinition& engine) const;
    // Each engine's speed recorder parameters (trainplugin::recorder_parameters),
    // for the F4 panel's vigilance lamp (`SL_PSS`).
    mutable std::unordered_map<const formats::EngineDefinition*, trainplugin::RecorderParameters> recorder_parameters_;
    [[nodiscard]] const trainplugin::RecorderParameters& recorder_parameters_of(const formats::EngineDefinition& engine) const;
    // The cab's air gauges (DTM, DTC1/2, DGR) from the realistic air's model
    // (CabView::AirGauges); remembered as gauges_openrts_air, on by default.
    mutable bool gauges_air_ = true;
    mutable bool gauges_air_loaded_ = false;
    // The realistic air is the only brake model (TrainSettings has none):
    // kept for the presets' bookkeeping, always on.
    mutable bool realistic_air_ = true;
    mutable bool realistic_air_loaded_ = false;
    [[nodiscard]] std::optional<CabView::AirGauges> air_gauges(const Unit& unit, std::size_t car) const;
    // The rails' state for the adhesion (simulation::RailCondition): 0 as
    // RTS, 1 by the weather (rain wet, snow snow), 2 dry, 3 wet, 4 snow, 5
    // ice, 6 leaves; remembered as rails, read at the first update.
    int rails_ = 1;
    bool rails_loaded_ = false;
    // TrainSettings::limit_brake_force, remembered as limit_brake_force.
    bool limit_brake_force_ = false;
    // TrainSettings::freight_auto_mode, remembered as freight_auto_mode
    // (load_brake_choices), on unless turned off (2026-12-03); applied with
    // the realistic air only.
    bool freight_auto_mode_ = true;
    // TrainSettings::physical_air, remembered as physical_air (experimental,
    // off unless turned on); applied with the realistic air only.
    bool physical_air_ = false;
    bool physical_air_run_ = false; // --physical-air
    // TrainSettings::derailment of every train this game runs: the player's
    // choice, remembered as derailment (on unless turned off), read at the
    // first train; --no-derail off for the run. A network game's trains keep
    // it on (derailment_now): the server decides for those it runs.
    mutable bool derailment_ = true;
    mutable bool derailment_loaded_ = false;
    bool no_derail_run_ = false; // --no-derail
    [[nodiscard]] bool derailment_choice() const; // derailment_, read if not yet
    [[nodiscard]] bool derailment_now() const;    // what the trains take
    // The speed posts' limits without the routes' +3 km/h
    // (SpeedLimits::set_without_tolerance), remembered as
    // limits_without_tolerance.
    bool limits_without_tolerance_ = false;
    // The brakes' condition of every train (Train::set_brake_condition: 0
    // none, 10 from the works .. 1 due for an overhaul) and the brake
    // pressing (TrainSettings::brake_force_factor, %), remembered as
    // brake_condition and brake_pressing; read with the rails.
    int brake_condition_ = 0;
    int brake_pressing_ = 100;
    std::string brake_custom_code_; // the player's own brake set, as brake_set_code() wrote it
    // The brakes' section (brake_settings_ui.hpp): its settings taken, and
    // what the driven train has now.
    void apply_brake_settings(const BrakeSettings& settings);
    [[nodiscard]] BrakeSettingsStatus brake_settings_status();
    [[nodiscard]] simulation::RailCondition rails_now() const noexcept;
    // cab_state() with openRTS's valve over Brakes.dll: the DLL's output with
    // its УР gauge showing the valve's УР.
    mutable dllhost::CarOutput patched_output_;
    // openRTS's brake log next to the tape (docs/tape.md, "The brake log"):
    // twice a second and at every change of a handle, the valve's position
    // and УР, the ЭПТ, what the DLL gives, every car's pressures.
    std::unique_ptr<std::ofstream> brake_log_;
    std::filesystem::path brake_log_path_;
    double brake_log_time_{}; // s since the tape started
    double brake_log_due_{};  // s until the next regular row
    std::vector<std::size_t> brake_log_cars_; // the cars with columns
    std::optional<bool> brake_log_block_; // the tape car's КЛУБ is the БЛОК (its parameters, read once)
    struct BrakeControls {
        int position = -2;
        bool ep = false;
        float independent = -9.0f;
        bool emergency = false;
        int throttle = -1;
        int reverser = -9;
        bool operator==(const BrakeControls&) const = default;
    };
    BrakeControls brake_log_last_;
    [[nodiscard]] BrakeControls brake_controls_at(std::size_t unit, std::size_t car) const;
    void open_brake_log();
    void close_brake_log();
    void log_brakes(double dt);
    void brake_log_header();
    float sway_scale_ = 1.0f; // body sway shown on the cars: 1 = the RTS model's size, 0 off
    bool random_loop_phase_ = true; // SoundInstance::set_random_loop_phase for every car

    // Panel: route paths and the consist picker.
    std::vector<formats::TrainPath> paths_;
    int path_choice_ = 0;
    std::vector<std::string> consists_; // virtual paths
    bool consists_listed_ = false;
    char filter_[96]{};
    int consist_choice_ = -1;
    std::string pending_load_;
    bool pending_path_ = false;
    std::optional<StartAt> start_at_; // with pending_path_: there, not on the chosen path (till one is chosen)
    std::optional<std::size_t> pending_uncouple_; // uncouple the driven train before this car
    std::optional<bool> pending_couple_;          // couple the driven train at its front (true) or rear
    // The open car menu: a coupling (the joint at a car's end) or a bogie.
    struct CarMenu {
        bool coupling = true;
        std::uint64_t train = 0; // simulation::Train::id()
        std::size_t car = 0;     // in that train
        bool front = true;       // the end / bogie towards the train front
        int highlight = 0;
        // Opened from F5 (a right click on a car's row): it stays however
        // far the camera is, in the cab too.
        bool remote = false;
    };
    // F5's right click: the car whose bogie or coupling to choose.
    std::optional<std::pair<std::uint64_t, std::size_t>> f5_car_pick_;
    struct CarMenuItem {
        int id;            // RTS's item id (0x463F84)
        const char* label; // English, translated when shown
    };
    std::optional<CarMenu> car_menu_;
    const CargoCatalog* cargo_catalog_ = nullptr;
    // Cars whose consist's cargo no pickup works, told in the log already.
    mutable std::set<std::string> consist_cargo_told_;
    std::map<std::pair<std::uint64_t, std::size_t>, std::optional<CargoPickup>> cargo_dirty_; // cars whose loads changed here, by train id: by which pickup
    double cargo_sent_at_ = -1.0;
    // Cargo models the cars' loads need (submit asks, update loads them).
    mutable std::vector<core::VirtualPath> cargo_wanted_;
    std::optional<CarMenu> last_car_menu_; // for car_menu_report()
    std::optional<int> car_menu_choice_; // picked in the window, done in update()
    [[nodiscard]] std::vector<CarMenuItem> car_menu_items(const CarMenu& menu) const;
    // The car menu nearest the aim and its score (car_menu_key's choice).
    [[nodiscard]] std::optional<std::pair<CarMenu, float>> pick_car_menu(const glm::vec3& eye, const glm::mat4& view_projection,
                                                                         glm::vec2 aim) const;
    void update_car_menu(const glm::vec3& eye);
    void do_car_menu_item(const CarMenu& menu, int id);
    void draw_car_menu();
public:
    // The server joined train `absorbed` to `survivor` (rts_server.exe's own
    // coupling, 0x4501E0): at `survivor`'s front or rear, `absorbed`'s front
    // or rear, `gap` metres between them. Not reported to the server again
    // (take_couplings). False when either train is not here or not placed.
    bool join_trains(std::uint64_t survivor, std::uint64_t absorbed, bool at_front, bool other_front, double gap);
    // The server cut train `id` before car `index` (another player at its
    // joint, 0x460E; or the cut this game asked, with its cocks and
    // couplers as asked): the same cut here, not told to it again. The ids
    // of the part with the cars before the cut (the train's own) and of the
    // rest; none when the train is not here.
    [[nodiscard]] std::optional<std::pair<std::uint64_t, std::uint64_t>> cut_train(std::uint64_t id, std::size_t index, bool close_cocks = true,
                                                                                   bool keep_open = true);

private:
    // The car menu's "Couple" (0x469ED8): unit `unit_index` coupled at its
    // end car `car` (front or rear) to the train standing within 5 m there,
    // both standing; ours takes another client's in. False with message_.
    // `keep_this`: this train goes on as the coupled one (a traffic train
    // coupling to cars), else the earlier unit does.
    bool couple_standing(std::size_t unit_index, std::size_t car, bool front, bool keep_this_train = false);
    // structure_by_server(): the cut asked of the server instead (true), the
    // part leaving as split() would make it; false: not such a game.
    bool ask_cut(std::size_t unit_index, std::size_t index, bool close_cocks, bool keep_open);
    // A coupling asked of the server (once a second at most for a pair).
    void ask_coupling(const simulation::Train& ours, const simulation::Train& other, bool front, bool other_front);
    // The car split() keeps the driver with (his cab's in the driven
    // train, else the first engine's), if any.
    [[nodiscard]] std::optional<std::size_t> driver_car(std::size_t unit_index) const;
    // Joins `absorbed`'s unit into `survivor`'s after Train::couple (as
    // resolve_contacts reports it); returns the survivor's index.
    // `announce` false: the server's own coupling, not told to it again.
    std::size_t merge_units(const simulation::Train* survivor, const simulation::Train* absorbed, bool absorbed_ahead,
                            bool absorbed_turned, bool announce = true);
    std::string message_;
    // The player's own control desk and the cab it works (step_desk).
    void step_desk(float dt, bool live, const std::optional<glm::vec3>& eye);
    // The handles of car `car`'s cab drawn where the real ones stand
    // (Desks::drawn). Asked as the cab is drawn: by what the desk and the
    // programs said last. The picture here only: cab_state(), and with it
    // the DLLs, the network and the saves, knows nothing of it.
    [[nodiscard]] std::vector<CabView::DrawnSwitch> desk_drawn(std::size_t car) const;
    // The cab now, made again when it is another (its driving car, its DLLs, its plugin).
    void refresh_hands(bool live, const std::optional<glm::vec3>& eye);
    [[nodiscard]] bool hands_alive() const;
    void read_cab(CabReadout& out) const;
    // The car of those hands; of a locomotive without a cab, the driven one.
    [[nodiscard]] std::size_t cab_car_or_driven() const;
    // Forward in the reverser's terms: +1, or -1 in a cab that faces the train's rear.
    [[nodiscard]] int cab_forward() const;
    Desks* desks_ = nullptr;
    struct HandsOf {
        enum class Kind : std::uint8_t { none, dll, helper, plugin, keys } kind = Kind::none;
        std::uint32_t serial = 0; // LegacyCab::serial
        const void* of = nullptr;
        std::size_t car = SIZE_MAX;
        bool own_brakes = false;
        bool operator==(const HandsOf&) const = default;
    };
    HandsOf hands_of_;
    std::weak_ptr<const void> hands_owner_; // the plugin's or the handles'
    std::unique_ptr<CabHands> hands_;
    ModNodes mod_nodes_; // set_mod_nodes
    ModColours mod_colours_; // set_mod_colours
};

} // namespace openrts::viewer
#endif
