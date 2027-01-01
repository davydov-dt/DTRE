// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The player's train when its locomotives run legacy RTS DLLs
// (docs/train-dll.md): owns the LegacyConsist, puts its controllers on the
// DLL engines, steps it before the simulation, routes the cab keys of the
// .sd (AssignKey) to CanSwitch, and shows the cab state in a window until
// the 3-D cab draws it.

#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <map>
#include <set>
#include <optional>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/trainplugin/legacy_consist.hpp>
#include <openrts/trainplugin/legacy_driver.hpp>

#include "viewer_scene.hpp"

namespace openrts::formats {
struct CabSwitch;
}

namespace openrts::viewer {

// RTS (docs/reverse/train-dll.md section 11): a key works a switch flagged
// CHECKDISTANCEONPRESS only with the engineer within its Radius of its
// Position. A cab of two ends in one shape (the VL60's: both desks, the
// same AssignKey at each) answers at the desk he is at, also while the
// camera is outside (Engineer::eye_in). The eye is taken, in cab
// coordinates and the .sd's Position as it is, as a click's pick does
// (0x528EA0); no eye (no 3-D cab): the key works it.
[[nodiscard]] bool key_reaches(const formats::CabSwitch& control, const std::optional<glm::vec3>& eye);

using LegacyCarRef = trainplugin::LegacyCarRef;

class LegacyCab {
public:
    // What its DLLs asked to open (their ShellExecute), since last asked.
    [[nodiscard]] std::vector<std::string> take_shell_asked() { take_log(); return std::exchange(shell_asked_, {}); }
    // nullptr when no car has a DLL (`status` empty) or the DLLs cannot run
    // (`status` says why).
    // `start_state`: the DLLs' Init state as an activity's TrainState (0 cold,
    // 1 on, 3 running), -1 running (the default).
    // `route`: for the library sounds RTS finds in the route's SOUND first (ROUTEFORWAGON).
    // `fresh`: a train just made (loaded, put back): its air as RTS's
    // (empty cars, the pressures Init writes, then every car the player's
    // engine's); else the train keeps its own (the DLLs again after a
    // consist change).
    [[nodiscard]] static std::unique_ptr<LegacyCab> attach(const core::Vfs& vfs, const std::vector<LegacyCarRef>& cars,
                                                           simulation::Train& train, std::string& status, int start_state = -1,
                                                           const core::VirtualPath* route = nullptr, bool fresh = false);

    // Before train.step(): one round trip with the host. Sound triggers per
    // car are added to `triggers` (exterior SMS), messages to the log.
    // `aux_triggers[car][library]`: what each AuxLibrary posted to its own
    // SMS (AuxLibrarySound).
    // Several trains: the player's first, then the parts cut off from it
    // (as the last reconsist ordered them); per train what its cars' DLLs
    // posted.
    using Triggers = trainplugin::LegacyDriver::Triggers;
    void step(const std::vector<const simulation::Train*>& trains, std::vector<Triggers>& posted);
    // SMS Var1..Var8 the DLL set for car `car`'s cab sound, if any.
    [[nodiscard]] const std::array<float, 8>* cab_sound_variables(std::size_t car) const;
    // Var1..Var8 of AuxLibrary `library`'s own SMS on car `car`, if any.
    [[nodiscard]] const std::array<float, 8>* aux_sound_variables(std::size_t car, std::size_t library) const;
    // Cab key presses and releases (when keyboard() is on). `eye`: the
    // engineer's eye in cab coordinates, wherever the camera is; none
    // without a 3-D cab (key_reaches).
    void key(const KeyEvent& event, const std::optional<glm::vec3>& eye);
    // The keys no longer reach the cab (the engineer left the car): the
    // buttons a key holds (NONFIXED) go back to their FixedState, as if let go.
    void release_keys();
    // Each frame: a NONFIXED switch whose key was let go is asked back to its
    // FixedState again until it is there (RTS 0x414340 steps it back once per
    // key delay; the DLL may refuse while another is held: the whistle and
    // the horn pressed together stuck on, testers 2026-11-26).
    // `dt`: the frame's s.
    void return_released(float dt = 0.0f);
    // A key of the player's cab bound to switch `id` the way `direction`
    // (+1 up, -1 down; 0 either) is down now (Brakes.dll's springs, as its
    // GetAsyncKeyState on the switch's AssignKey).
    [[nodiscard]] bool key_held(std::uint32_t id, int direction) const;
    // Switch `id` of the player's cab to `state` (through the DLL's
    // CanSwitch / Switched, as a key would; --capture-switch).
    void set_switch(std::uint32_t id, std::uint32_t state) { operate(id, state); }
    // The mouse on switch `id` of the player's cab: a click (0, RTS's
    // ping-pong step) or the wheel (+1 / -1). A click on a NONFIXED switch
    // (a button) presses it: one step up, held until release() (RTS 0x4121BC).
    // `car`: whose interior (a salon's stop valve); SIZE_MAX: the player's cab.
    void click(std::uint32_t id, int direction, bool shift, std::size_t car = SIZE_MAX);
    // Whether car `car` has an interior the host works (its switches answer clicks).
    [[nodiscard]] bool has_cab(std::size_t car) const;
    // The left button let go: a held button returns to its FixedState (held
    // min_hold at least: a quick click is let go by return_mouse).
    void release();
    // Each frame (whatever the keys): the buttons a quick click let go of
    // before min_hold, back to their FixedState once it has passed.
    void return_mouse(float dt);
    // A press on a CONTROLLERX / CONTROLLERY switch takes hold of it instead
    // of clicking it (RTS 0x4121BC; false: not such a switch).
    // `frames_per_state`: CabView::switch_frames_per_state (0: no animated node).
    bool grab(std::uint32_t id, float frames_per_state, std::size_t car = SIZE_MAX);
    [[nodiscard]] bool dragging() const noexcept { return drag_.has_value(); }
    // The DLLs' messages kept for the cab's log window (the last 40).
    [[nodiscard]] const std::deque<std::string>& log_lines() const noexcept { return log_; }
    // The switch the mouse holds, if any.
    [[nodiscard]] std::optional<std::uint32_t> dragged_switch() const noexcept {
        return drag_ ? std::optional<std::uint32_t>{drag_->id} : std::nullopt;
    }
    // The cursor moved `dx`, `dy` pixels (y down) with the switch in hand:
    // with SwitchPrecision its frame follows (PrecX * dx + PrecY * dy frames,
    // 0x437E64); without, one step in the move's direction (right or up: +1)
    // and the hold ends; with `shift` a KEY switch's key comes out (RTS
    // 0x437AA4: at InitialState + 1).
    void drag(float dx, float dy, bool shift = false);
    // Let go (0x527190): a controller takes the nearest position, a PRECISE
    // switch stays; a NONFIXED one returns to its FixedState.
    void drag_end();
    // The player's own control desk (cab_hands.hpp) on switch `id` of the
    // player's cab, the way a click goes. desk_set: to `state`, false when
    // the DLL refuses; desk_slide: a smooth one by `delta` positions, as a
    // drag; desk_let_go: a NONFIXED one back to its FixedState. While the
    // desk holds it (desk_hold) no spring of the cab takes it back; a
    // `smooth` one let go takes its nearest position.
    bool desk_set(std::uint32_t id, std::uint32_t state);
    bool desk_slide(std::uint32_t id, float delta);
    void desk_let_go(std::uint32_t id);
    void desk_hold(std::uint32_t id, bool held, bool smooth);
    [[nodiscard]] bool desk_holds(const std::uint32_t id) const { return desk_held_.contains(id); }
    // The mouse or a key has switch `id` of the player's cab now; how many
    // times they moved it.
    [[nodiscard]] bool in_hand(std::uint32_t id) const;
    [[nodiscard]] std::uint32_t touched(std::uint32_t id) const;
    // The player's cab's .sd (null: none); this LegacyCab's own number, for
    // who keeps something made from it.
    [[nodiscard]] const formats::CabDescription* description() const { return cab_of(player()); }
    [[nodiscard]] std::uint32_t serial() const noexcept { return serial_; }
    // `extra`: more of the window, drawn under the cab keys checkbox.
    void draw_window(const std::function<void()>& extra = {});

    // Cars coupled on or cut off: the host's trains as they are now (the
    // player's first, then the parts cut off from it, whose DLLs go on
    // running). The DLLs keep their state and regroup
    // (LegacyConsist::reconsist); the player's train's DLL engines get
    // their controllers (the other trains' are the caller's to set). When
    // the player's engine is not in the first train, player() is none
    // until enter(). False: the host failed (attach again).
    void set_train_types(std::vector<std::uint32_t> types) {
        if (driver_) driver_->consist().set_train_types(std::move(types));
    }
    void set_train_starts(std::vector<std::int16_t> starts) {
        if (driver_) driver_->consist().set_train_starts(std::move(starts));
    }
    // The DLL trains' air under the realistic air model (LegacyConsist::set_air).
    void set_air(const trainplugin::DllAir mode) {
        if (driver_) driver_->consist().set_air(mode);
    }
    [[nodiscard]] trainplugin::DllAir air() const { return driver_ ? driver_->consist().air() : trainplugin::DllAir::rts; }
    // openRTS's cab brake devices (LegacyConsist::set_own_brakes).
    void set_own_brakes(const bool own, const bool books) {
        if (driver_) driver_->consist().set_own_brakes(own, books);
    }
    [[nodiscard]] bool own_brakes() const { return driver_ && driver_->consist().own_brakes(); }
    // openRTS's КЛУБ-У (LegacyConsist::set_own_klub).
    void set_own_klub(const bool own) {
        if (driver_) driver_->consist().set_own_klub(own);
    }
    [[nodiscard]] std::size_t klub_cars() const { return driver_ ? driver_->consist().klub_cars() : 0; }
    // openRTS's КЛУБ on car `car` of the driven train (null: none working there).
    [[nodiscard]] const simulation::KlubState* klub_state(const std::size_t car) const { return driver_ ? driver_->consist().klub_state(car) : nullptr; }
    // The kilometre its ЭК shows on a line the train is not on (LegacyConsist::klub_milepost).
    [[nodiscard]] std::optional<float> klub_milepost(const std::size_t car) const { return driver_ ? driver_->consist().klub_milepost(car) : std::nullopt; }
    [[nodiscard]] std::size_t without_brakes_dll() const { return driver_ ? driver_->consist().without_brakes_dll() : 0; }
    // Made with openRTS's САВПЭ: the cars' Usavp.dll not loaded.
    [[nodiscard]] bool savpe_stubbed() const { return driver_ && driver_->consist().savpe_stubbed(); }
    // Usavp.dll kept for an ИТП, openRTS's САВПЭ beside it (LegacyConsist::savpe_beside).
    [[nodiscard]] bool savpe_beside() const { return driver_ && driver_->consist().savpe_beside(); }
    [[nodiscard]] std::size_t take_restored() { return driver_ ? driver_->consist().take_restored() : 0; }
    bool reconsist(const core::Vfs& vfs, const std::vector<std::vector<LegacyCarRef>>& trains,
                   const std::vector<simulation::Train*>& sims);
    [[nodiscard]] std::size_t trains() const { return driver_ ? driver_->consist().trains() : 0; }
    [[nodiscard]] std::size_t train_size(std::size_t train) const { return driver_ ? driver_->consist().train_size(train) : 0; }
    // Train `train`'s car `car` (0: the player's train).
    [[nodiscard]] const dllhost::CarOutput* output(std::size_t train, std::size_t car) const {
        return driver_ ? driver_->consist().output(train, car) : nullptr;
    }
    [[nodiscard]] bool has_dll(std::size_t train, std::size_t car) const { return driver_ && driver_->consist().has_dll(train, car); }
    // The car's Brakes.dll controls as openRTS's valve reads them
    // (LegacyConsist::cab_brakes).
    [[nodiscard]] trainplugin::CabBrakes cab_brakes(std::size_t train, std::size_t car) const {
        return driver_ ? driver_->consist().cab_brakes(train, car) : trainplugin::CabBrakes{};
    }
    [[nodiscard]] std::unique_ptr<simulation::CarModule> controller(std::size_t train, std::size_t car) const {
        return driver_ ? driver_->consist().controller(train, car) : nullptr;
    }
    [[nodiscard]] const std::array<float, 8>* sound_variables(std::size_t train, std::size_t car) const;
    [[nodiscard]] const std::array<float, 8>* aux_sound_variables(std::size_t train, std::size_t car, std::size_t library) const;
    // The player takes locomotive `car` (the engineer walked into its cab):
    // the host enters it (Init, ChangeLoco, the multiple-unit groups) and its
    // cab's keys are bound. False when it has no DLL or the host refuses.
    // `state`: an activity's TrainState for its DLL's Init (0 cold, 1 on), -1 running.
    bool enter(std::size_t car, const simulation::Train& train, int state = -1);
    // The cab keys have the keyboard: chosen (with the free camera, whose
    // WASD they take), or always while the engineer is on foot (he walks
    // with the arrows, as in RTS, where a cab's keys work at once).
    [[nodiscard]] bool keyboard() const noexcept { return keyboard_ || on_foot_; }
    void set_keyboard(bool on) noexcept { keyboard_ = on; }
    // The engineer on foot (in a chair, walking about, outside), each frame.
    void set_on_foot(bool on) noexcept { on_foot_ = on; }
    [[nodiscard]] bool on_foot() const noexcept { return on_foot_; }
    [[nodiscard]] bool alive() const { return driver_ && driver_->consist().alive(); }
    // A saved game: the DLLs' state by car key (LegacyConsist::save_state /
    // restore_state). False: no DLLs running, or the host failed.
    [[nodiscard]] bool save_state(std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>>& states) {
        return driver_ && driver_->consist().save_state(states);
    }
    bool restore_state(const std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>>& states) {
        return driver_ && driver_->consist().restore_state(states);
    }

    // A helper's hands on the engineer's cab (docs/net.md, "Players and
    // helpers"): no DLLs here; the cab is what the engineer's DLLs showed
    // last (`output`), its .sd this side's (`cab`), and what the hands do
    // (a switch to a state, a drag) goes to the engineer. The clicks, the
    // drags and the keys work as on a cab of one's own.
    struct Remote {
        std::function<const dllhost::CarOutput*(std::size_t car)> output;
        std::function<const formats::CabDescription*(std::size_t car)> cab;
        std::function<void(std::size_t car, std::uint32_t id, std::uint32_t state)> operate;
        std::function<void(std::size_t car, std::uint32_t id, float delta, bool release)> drag;
    };
    [[nodiscard]] static std::unique_ptr<LegacyCab> remote(Remote target, std::size_t player);
    // The cab the helper is at (its keys bound).
    void set_remote_player(std::size_t car);
    // A click on a screen's sub-object (CabScreens::pick): to the DLLs as a
    // switch request marked dllhost::screen_click_flag (the same road a
    // switch takes, the network's too). `car`: SIZE_MAX the player's.
    void click_screen(std::uint32_t display, std::size_t object, std::size_t car = SIZE_MAX);
    // The DLLs' output for the car (SIZE_MAX: the player's); null: none yet.
    [[nodiscard]] const dllhost::CarOutput* output_of(std::size_t car = SIZE_MAX) const { return out_of(car_or_player(car)); }
    // The engineer's side: a helper's hand, done here as his own would be.
    bool operate_switch(std::size_t car, std::uint32_t id, std::uint32_t state);
    void drag_switch(std::size_t car, std::uint32_t id, float delta, bool release);
    [[nodiscard]] std::size_t player() const { return driver_ ? driver_->consist().player() : remote_ ? remote_player_ : SIZE_MAX; }
    // The farthest RTSGetTrackItems asked for in the last step, m.
    [[nodiscard]] float items_wanted() const { return driver_ ? driver_->consist().items_wanted() : 0.0f; }
    // What the DLLs asked of the tape in the last step, once.
    [[nodiscard]] trainplugin::LegacyConsist::TapeRequest take_tape_request() {
        return driver_ ? driver_->consist().take_tape_request() : trainplugin::LegacyConsist::TapeRequest{};
    }
    [[nodiscard]] bool has_dll(std::size_t car) const { return driver_ && driver_->consist().has_dll(car); }
    [[nodiscard]] const dllhost::CarOutput* output(std::size_t car) const { return driver_ ? driver_->consist().output(car) : nullptr; }
    // SMS Var1..Var8 the DLL set for car `car` (exterior), if any.
    [[nodiscard]] const std::array<float, 8>* sound_variables(std::size_t car) const;

private:
    struct Binding {
        std::uint32_t id{};
        int key{};          // GLFW key code
        bool shift = false, ctrl = false;
        int direction{};    // +1 / -1 (two keys), 0 (one key: as a click)
        bool numpad = false; // the КЛУБ's on the keypad: only while klub_numpad_active()
    };
    // RTS's switch activation (0x437AA4): the next state of switch `id` for
    // a click (0) or a step up / down (+1 / -1).
    [[nodiscard]] std::uint32_t next_state(std::uint32_t id, int direction, bool shift, std::size_t car = SIZE_MAX);
    // False: the DLL refused it.
    bool operate(std::uint32_t id, std::uint32_t state, std::size_t car = SIZE_MAX, bool by_desk = false);
    void bind_keys(std::size_t car);
    // The cab's state and .sd, and the hand's way to the DLLs: the consist
    // here, or the engineer's for a helper (remote_).
    [[nodiscard]] const dllhost::CarOutput* out_of(std::size_t car) const;
    [[nodiscard]] const formats::CabDescription* cab_of(std::size_t car) const;
    // False: the DLL refused it (a helper's goes over the network: true).
    bool apply_operate(std::size_t car, std::uint32_t id, std::uint32_t state);
    bool apply_drag(std::size_t car, std::uint32_t id, float delta, bool release);
    void take_log();
    [[nodiscard]] bool working() const noexcept { return driver_ != nullptr || remote_.has_value(); }
    std::vector<std::string> shell_asked_; // take_shell_asked
    std::optional<Remote> remote_;
    std::size_t remote_player_ = SIZE_MAX;
    [[nodiscard]] std::size_t car_or_player(std::size_t car) const;
    void log(std::string line);

    // The trains' DLLs (null: a helper's hands, remote_).
    std::unique_ptr<trainplugin::LegacyDriver> driver_;
    std::vector<Binding> bindings_;
    std::set<int> keys_down_; // the GLFW keys down, as the cab's key events left them
    std::set<std::uint32_t> returning_; // NONFIXED switches let go, not yet back (return_released)
    // The NONFIXED switches each key's press moved: its release returns these
    // alone (testers 2026-11-26: letting go of the whistle's Space returned
    // the ЭД4М's brake switch on Shift+Space too, its brakes let off).
    std::map<int, std::set<std::uint32_t>> pressed_by_key_;
    // When each NONFIXED switch was pressed (clock_): one let go sooner than
    // min_hold after stays pressed till then, so the DLL's step sees it (a
    // quick tap of the РБ fell between two steps; testers 2026-11-26).
    std::map<std::uint32_t, double> pressed_at_;
    double clock_ = 0.0;
    bool start_returned_ = false; // the NONFIXED switches its DLL's Init left pressed sent back (return_released)
    static constexpr double min_hold = 0.2;
    std::map<std::uint64_t, std::uint8_t> going_down_; // ping-pong direction per car << 32 | switch id
    struct Held {
        std::size_t car{};
        std::uint32_t id{};
        double at{}; // mouse_clock_ at the press
    };
    std::optional<Held> held_; // the button the mouse holds down
    std::vector<Held> letting_go_; // let go before min_hold: return_mouse
    double mouse_clock_ = 0.0;
    // car << 32 | id: the NONFIXED switches this cab moved off their
    // FixedState and has not sent back. A let-go sends them back whatever
    // the cab's state shows: it lags a press (the DLL's step every 50 ms; a
    // helper's, the next cab packet, made before the press got there), and
    // a let-go that read it as back at rest left the horn blowing (testers
    // 2026-12-05).
    std::set<std::uint64_t> off_rest_;
    // Switch `id` of `car` back to its FixedState (it shows off it, or this
    // cab moved it and has not sent it back).
    void let_go(std::size_t car, std::uint32_t id);
    struct Drag {
        std::size_t car{};
        std::uint32_t id{};
        float frames_per_state{}; // > 0: dragged smoothly (SwitchPrecision)
        float precision[2]{};
        std::uint32_t flags{};
    };
    std::optional<Drag> drag_; // the switch the mouse holds
    std::map<std::uint32_t, bool> desk_held_;          // desk_hold: true a smooth one
    std::map<std::uint32_t, std::uint32_t> touched_;   // by the player's cab's switch
    std::uint32_t serial_ = next_serial();
    [[nodiscard]] static std::uint32_t next_serial() noexcept;
    void release_desk(); // before the player's cab becomes another one
    std::deque<std::string> log_;
    // The host's stop as last logged: once, not every frame (2026-12-12: the
    // line filled the DLL's messages, the DLL's own last words pushed out).
    std::string stop_logged_;
    bool busy_logged_ = false;
public:
    // What the DLLs see of the world (signals, speed limits), set before each step.
    trainplugin::LegacyWorld& world() noexcept { return driver_ ? driver_->world() : world_; }
    [[nodiscard]] const trainplugin::LegacyWorld& world() const noexcept { return driver_ ? driver_->world() : world_; }
    // The trains' DLL driver (null for a helper's hands).
    [[nodiscard]] trainplugin::LegacyDriver* driver() noexcept { return driver_.get(); }
    [[nodiscard]] const trainplugin::LegacyDriver* driver() const noexcept { return driver_.get(); }

private:
    trainplugin::LegacyWorld world_;
    bool keyboard_ = false;
    bool on_foot_ = false;
    char filter_[64]{};
};

// GLFW key code (and modifiers) of an RTS AssignKey text ("A", "Shift+;",
// "Ctrl+5", "Space", "<"); 0 when unknown.
struct CabKey {
    int key = 0;
    bool shift = false, ctrl = false;
};
[[nodiscard]] CabKey parse_cab_key(std::string_view text);

} // namespace openrts::viewer
