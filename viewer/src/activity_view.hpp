// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <openrts/formats/activity.hpp>
#include <openrts/simulation/signals.hpp>

namespace openrts::viewer {

// A train of the scenario: its service and its number in it (TrainID ( s t )).
struct ActivityTrainId {
    std::uint32_t service{};
    std::uint32_t train{};
    friend bool operator==(const ActivityTrainId&, const ActivityTrainId&) = default;
    friend bool operator<(const ActivityTrainId& a, const ActivityTrainId& b) {
        return a.service != b.service ? a.service < b.service : a.train < b.train;
    }
};

// A car: by its place in a train now (from the head from 0, negative from
// the tail: -1 the last), or by its scenario ID (ssss-tttt-nnnn: the service
// and train it started in and its consist UiD; `by_id`).
struct ActivityCarRef {
    ActivityTrainId train{};
    std::int32_t number = 0;
    bool by_id = false;
};

// A scenario's train cut in two (UncoupleCars): the id it had (the part
// that keeps it), the cars of its head and tail parts, the IDs of the cars
// of the part that went (the cut).
struct ActivityUncoupling {
    ActivityTrainId train{};
    std::size_t head{}, tail{};
    std::vector<ActivityCarRef> cut;
    std::optional<ActivityTrainId> cut_id; // the part that went: the id it has now
};

// AssignService: how a train goes over to its new service.
struct ActivityAssignment {
    std::string type;       // NewType as written (STATIC, TRAFFIC, PLAYER...); empty: the service's own
    bool new_path = false;  // NewPathLoad is there: without it the train keeps the path it has
    std::string path;       // its path file; empty: the service's own path
    std::string seek_next;  // NewPathSeekNext: the car whose place on the path counts (WAGON_FRONT...)
};

// UncoupleCars as an outcome: the train cut before car `index` (from 0).
struct ActivityCutOrder {
    ActivityTrainId train{};
    std::int32_t start = 0;                    // StartNum: that many cars stay at the head; negative: go from the tail
    std::optional<ActivityCarRef> start_car;   // StartID: the first car of the tail part
    bool reversed = false;                     // the head part is the one that goes
    bool shut_valves = false;                  // the end cocks at the cut closed
    std::optional<ActivityTrainId> new_id;     // the part that goes
    std::string new_type;                      // its kind (empty: its service's)
    ActivityAssignment assignment;             // its path
};

// What fails a scenario by its FailActivityOn... words.
enum class ActivityFailure : std::uint8_t { red_signal, stop_signal, forced_junction, coupling_break, derailed };

// SetDefaultUncouple: what a cut from the train becomes (its NewID and
// NewType); MainWagon, the car that always stays in the train's own part.
struct ActivityUncoupleRule {
    std::optional<ActivityTrainId> new_id;
    std::string new_type; // STATIC, TRAFFIC, ... as written (empty: as it was)
    std::optional<ActivityCarRef> main_wagon;
};

// The world a scenario's events look at and act on: the trains by their
// scenario ids, the player, the signals, the sounds (the route scene's
// TrainView and SignalSystem; a test's fake).
class ActivityWorld {
public:
    virtual ~ActivityWorld() = default;
    // The player is in the cab of the train (PlayerBoardsTrain).
    [[nodiscard]] virtual bool in_cab(ActivityTrainId train) const = 0;
    // The train at `at` within `radius` m on the ground (ReachLocation),
    // `reach` as written: WAGON_ANY (any car), WAGON_ALL, WAGON_FRONT,
    // WAGON_BACK, WAGON_PLAYER (the player's car), PLAYER, WAGON_NUM n.
    [[nodiscard]] virtual bool near(ActivityTrainId train, const formats::ActivityPoint& at, double radius, std::string_view reach) const = 0;
    // A car's state variable for WagonState (activity_WagonStateVariables:
    // Area WAGON / CABIN / SALON, the variable, Idx, SubIdx; pressures in
    // kgf/cm2, speeds in m/s); nullopt: not known here.
    [[nodiscard]] virtual std::optional<double> car_value(const ActivityCarRef& car, std::string_view area, std::string_view name,
                                                          int idx, int sub) const = 0;
    // Couplings since the last call: the trains that came together (CoupleCars).
    [[nodiscard]] virtual std::vector<std::pair<ActivityTrainId, ActivityTrainId>> take_couplings() = 0;
    // The train `from` is `to` from now on (AssignService).
    virtual void reassign(ActivityTrainId from, ActivityTrainId to, const ActivityAssignment& how) = 0;
    // A train of that id is on the track.
    [[nodiscard]] virtual bool has_train(ActivityTrainId /*train*/) const { return true; }
    // The scenario's train the player drives now (nullopt: not known here).
    [[nodiscard]] virtual std::optional<ActivityTrainId> player_train() const { return std::nullopt; }
    // ReachEndPoint: how far the train's head is from its path's end, m
    // (0: it stands there; nullopt without a path).
    [[nodiscard]] virtual std::optional<double> to_path_end(ActivityTrainId /*train*/) const { return std::nullopt; }
    // StopAtStation / DepartFromStation: the boarding at that stop of the
    // train's timetable (from 0; -1 any) has begun / is over (`left`).
    [[nodiscard]] virtual bool station_reached(ActivityTrainId /*train*/, std::int32_t /*station*/, bool /*left*/) const { return false; }
    // RemoveTrain: off the track (out of the player's sight, unless its
    // service has FORCE_REMOVAL).
    virtual void remove_train(ActivityTrainId /*train*/) {}
    // UncoupleCars; false: no such cars.
    virtual bool uncouple(const ActivityCutOrder& /*order*/) { return false; }
    // ApplyEmergencyBrake: the emergency valve of the player's train's car
    // open for `time` s; not positive: every one shut.
    virtual void emergency_brake(ActivityTrainId /*train*/, std::int32_t /*car*/, double /*time*/) {}
    // SetSignalMode: the signals ahead of the train as for a shunting move, or as usual.
    virtual void set_signal_mode(ActivityTrainId /*train*/, bool /*shunting*/) {}
    // What the player's train has done since the last call of what
    // FailActivityOn... may forbid.
    [[nodiscard]] virtual std::vector<ActivityFailure> take_failures() { return {}; }
    // The signal at `at` (its world object) held as `value`, or back to its
    // script (nullopt; SignalOverride's Cancel). False: no signal there.
    virtual bool override_signal(const formats::ActivityPoint& at, const std::optional<simulation::SignalOverride>& value) = 0;
    // SendSoundTrigger: the code to scenario object `object`'s sound (-1:
    // to the sounds of `car` itself).
    virtual void sound_trigger(std::int32_t object, std::uint32_t code, const ActivityCarRef& car) = 0;
    // ModifyWagons: a WagonGroup on the train's cars (RTS 0x4FA374): chocks,
    // hoses and end cocks at the group's ends, handbrakes on its cars.
    virtual void modify_wagons(ActivityTrainId train, const formats::ActivityWagonGroup& group) = 0;
    // ReachReversePoint: the reverse points of its path the train has
    // reached; nullopt without a path.
    [[nodiscard]] virtual std::optional<std::size_t> reverse_points_reached(ActivityTrainId /*train*/) const { return std::nullopt; }
    // The cars of the train now (a WagonState without WagonNum / WagonID
    // looks at each of them).
    [[nodiscard]] virtual std::size_t car_count(ActivityTrainId /*train*/) const { return 1; }
    // The scenario's trains cut since the last call (UncoupleCars).
    [[nodiscard]] virtual std::vector<ActivityUncoupling> take_uncouplings() { return {}; }
    // SetDefaultUncouple: the ids of the cuts from `train` from now on.
    virtual void set_default_uncouple(ActivityTrainId /*train*/, const ActivityUncoupleRule& /*rule*/) {}
    // ChangeServiceStartupType: a service's trains not started yet start at
    // their times (`starts`) or not at all (NONE).
    virtual void set_service_startup(std::uint32_t /*service*/, bool /*starts*/) {}
    // SpawnTrain ( ServiceID TrainID ): that traffic train starts now.
    virtual void spawn_train(ActivityTrainId /*train*/) {}
    // SetSpeedLimit: the train's speed limit (m/s) till another; not
    // positive: none.
    virtual void set_speed_limit(ActivityTrainId /*train*/, float /*limit*/) {}
    // Traffic (docs/traffic.md). The trains that came into play since the
    // last call (a traffic train started at its time: OnStart).
    [[nodiscard]] virtual std::vector<ActivityTrainId> take_started() { return {}; }
    // ReleaseBlockPoint / EnableBlockPoint: service 0 the global points,
    // point -1 every one of them; an enabled one does not hold a train
    // within `distance` m of it whose way runs past it already.
    virtual void set_block_point(std::uint32_t /*service*/, std::int32_t /*point*/, bool /*enabled*/, double /*distance*/) {}
    // ModifyVelocity: the train's maximum speed (m/s) and its rates (m/s^2);
    // not positive leaves one as it is.
    virtual void modify_velocity(ActivityTrainId /*train*/, float /*speed*/, float /*acceleration*/, float /*deceleration*/) {}
    // Start / StopIgnoringSignals ( NORMAL ), Start / StopIgnoringSpeedLimits:
    // what a traffic train keeps to from now on.
    virtual void ignore_signals(ActivityTrainId /*train*/, bool /*on*/) {}
    virtual void ignore_speed_limits(ActivityTrainId /*train*/, bool /*on*/) {}
    // WaitHere: a traffic train stands for `time` s (not positive: till told otherwise).
    virtual void wait_here(ActivityTrainId /*train*/, double /*time*/) {}
};

// An RTS scenario while it runs (docs/activities.md; RTS's activity.pdf):
// its events and what they say. Once the trains stand, the start's events
// (ActivityStarts) run; then every frame the armed events (enabled, their
// activation level above 0; their service in play, but for the start, the
// menu, the messages, the clock and the timers) whose condition holds:
// ReachLocation, PlayerBoardsTrain, CoupleCars, timers, WagonState (while
// its train's state is tracked, or once by CheckWagonState); the menu items
// picked (OnMenuSelect, F8), the messages closed (OnCloseMessageBox) and
// the services' starts (OnStart) fire theirs. An event runs its outcomes in
// order at once, Suspend pausing it in game time (ActivateEvent resumes it),
// a modal message holding the game and every pause till it is closed; it
// fires once unless Permanent, and EnableEvent does not bring it back (RTS
// 0x5C9DB4). A traffic train coming into play (ActivityWorld::take_started)
// brings its service's events in; block points are released and enabled,
// traffic slowed (ModifyVelocity) and stopped (WaitHere) through the world.
// What is not run yet (SpawnTrain, tasks, saves...) the log names.
class ActivityView {
public:
    explicit ActivityView(std::shared_ptr<const formats::Activity> activity);

    [[nodiscard]] const formats::Activity& activity() const noexcept { return *activity_; }
    // The start's events, once (`time_of_day`: s into the day).
    void start(double time_of_day, ActivityWorld& world);
    [[nodiscard]] bool started() const noexcept { return started_; }
    // One frame of `elapsed` s; `game`: s of the game's time in it, when
    // that runs faster (SceneClock::pace). The scripts wait by the game's
    // time, a hint and a message stay on the screen by the frame's.
    void update(float elapsed, double time_of_day, ActivityWorld& world, std::optional<float> game = std::nullopt);
    void toggle_journal() noexcept { journal_open_ = !journal_open_; }
    // F8: the scenario's menu (SetMainMenu's) open or shut.
    // ShowActivityMenu's menu is shown once: F8 opens the main one again.
    void toggle_menu() noexcept {
        menu_open_ = !menu_open_;
        shown_menu_ = -1;
    }
    // An item of a menu picked: its OnMenuSelect events run at the next update.
    void choose(std::int32_t menu, std::int32_t item);
    // An item as it is now: (visible, enabled); nullopt: no such item.
    [[nodiscard]] std::optional<std::pair<bool, bool>> menu_item(std::int32_t menu, std::int32_t item) const;
    // A modal message is open: the game waits for it.
    [[nodiscard]] bool holds() const;
    // The open message closed by a button (ID_OK, ID_CANCEL, ID_YES, ID_NO).
    void close_message(std::string_view button = "ID_OK");
    // ImGui: the message windows, the hint, the menu, the journal.
    void draw();

    struct Entry {
        double time{}; // s into the day
        std::string title;
        std::string text;
    };
    [[nodiscard]] const std::vector<Entry>& journal() const noexcept { return journal_; }
    // The conditions and outcomes met that openRTS does not run yet.
    [[nodiscard]] const std::set<std::string>& not_run() const noexcept { return not_run_; }
    [[nodiscard]] std::int32_t main_menu() const noexcept { return main_menu_; }
    enum class Outcome : std::uint8_t { running, succeeded, failed };
    [[nodiscard]] Outcome outcome() const noexcept { return outcome_; }
    [[nodiscard]] std::size_t open_messages() const noexcept { return windows_.size(); }
    [[nodiscard]] ActivityTrainId player() const noexcept { return player_; }
    // What the scenario waits for now: its events ready to fire and the ones
    // in a Suspend (`suspended`: s of it left, 0: none), for the log of an
    // automated run and the tests.
    struct Waiting {
        std::uint32_t service{};
        const formats::ActivityEvent* event = nullptr;
        double suspended{};
        bool in_play = false; // a train of its service is in play
    };
    [[nodiscard]] std::vector<Waiting> waiting() const;
    // The events that have fired so far, each counted once.
    [[nodiscard]] std::size_t events_fired() const noexcept { return fired_.size(); }
    // A saved game: the scenario where it stands - its clock, each event's
    // state, the scripts waiting, the services in play, the cars tracked,
    // the journal and the messages open. load() puts it back over this
    // scenario made anew (not started: its start events do not run again).
    [[nodiscard]] std::string save() const;
    void load(const std::string& text);

private:
    struct Window {
        Entry entry;
        std::int32_t id = -1;             // MsgID
        std::vector<std::string> buttons; // ID_OK, ID_CANCEL, ID_YES, ID_NO
        bool modal = false;
        float expires = 0.0f; // s left; 0: till closed
        std::uint32_t colour = 0; // Colour ( AARRGGBB ): the text's; 0: the usual
    };
    // The service number of the global events (a service may be 0 itself).
    static constexpr std::uint32_t global_events = 0xFFFFFFFFu;
    struct EventState {
        std::uint32_t service{}; // global_events: a global event
        const formats::ActivityEvent* event = nullptr;
        bool enabled = true;
        std::int32_t level = 1;  // ActivationLevel: armed above 0
        double left{};           // ActivateByTimer: s of the game's time left, counted while enabled
        bool held = false;       // its condition held last time (a Permanent one fires as it comes true)
        bool completed = false;  // it has fired (a Permanent one never completes)
        // WagonState: each relation's last value (the dynamic ones), by car
        // (by_id, the train, the number) and the relation.
        std::map<std::tuple<bool, std::uint32_t, std::uint32_t, std::int32_t, std::size_t>, double> last;
    };
    // StartWagonStateTracking / CheckWagonState: the cars looked at (its
    // WagonRange or WagonList), none given: every car of the train.
    struct CarSet {
        std::optional<std::vector<ActivityCarRef>> cars;
    };
    struct Script {
        const formats::ActivityEvent* event = nullptr;
        std::uint32_t service{};
        ActivityTrainId train{};
        std::size_t next{};
        double wait{}; // s of Suspend left (1000000: till ActivateEvent, as RTS)
        bool running = false; // its outcomes run now (an outcome of its may fire others)
    };
    using ScriptAt = std::list<Script>::iterator;
    // A train of the service: the player's, the first in play, the first written.
    [[nodiscard]] ActivityTrainId train_of(std::uint32_t service) const;
    // The trains whose doings the events of `service` are asked about: its
    // trains in play; the player's for the global events.
    [[nodiscard]] std::vector<ActivityTrainId> trains_of(std::uint32_t service) const;
    // Enabled, not fired yet, its level above 0, its service in play or not:
    // what the start, a menu's item, a message closed, the clock and a timer
    // ask (RTS 0x5C9C08, 0x5CC91C: every service's events).
    [[nodiscard]] static bool ready(const EventState& state) { return state.enabled && !state.completed && state.level > 0; }
    [[nodiscard]] bool in_play(std::uint32_t service) const;
    // As the log and a save write it: 0 for the global events.
    [[nodiscard]] static std::uint32_t shown(const std::uint32_t service) { return service == global_events ? 0u : service; }
    // Service numbers as written: -1 the global events, -2 `own`.
    [[nodiscard]] std::uint32_t service_in(double written, std::uint32_t own) const;
    [[nodiscard]] bool holds_now(EventState& state, ActivityTrainId own, ActivityWorld& world,
                                 const std::vector<std::pair<ActivityTrainId, ActivityTrainId>>& couplings, bool check_once);
    [[nodiscard]] std::optional<bool> wagon_state(EventState& state, const formats::ActivityNode& condition, ActivityTrainId own,
                                                  ActivityWorld& world, bool check_once);
    // The event's outcomes run at once, from the first or on from its Suspend.
    void fire(EventState& state, ActivityTrainId train, ActivityWorld& world);
    // The script's outcomes till a Suspend (it stays) or the last (it goes).
    void run(ScriptAt script, ActivityWorld& world);
    // The timers, the clock and the pauses, `step` s of the game's time on.
    void count_down(double step, ActivityWorld& world);
    // A train comes into play as one of its service: OnStart.
    void start_train(ActivityTrainId train, ActivityWorld& world);
    // OnActivationLevel, as RTS asks it at every change of a level.
    void check_level(EventState& state, ActivityWorld& world);
    // Returns false when the script waits (a Suspend).
    bool run_outcome(Script& script, const formats::ActivityNode& outcome, ActivityWorld& world);
    void assign(ActivityTrainId from, ActivityTrainId to, const ActivityAssignment& how, ActivityWorld& world);
    void say(const formats::ActivityNode& outcome);
    void show(Window window);
    // The scenario's end said: the window; its events go on (RTS 0x41B4F4).
    void finish(Outcome outcome, const std::string& reason = {});
    // The events of the trains whose state CheckWagonState looks at now.
    void check_wagons(ActivityTrainId train, const CarSet& cars, ActivityWorld& world);
    // The cars a WagonRange / WagonList under `node` names in `train`.
    [[nodiscard]] static CarSet car_set(const formats::ActivityNode& node, ActivityTrainId train);
    // The cars a WagonState without WagonNum / WagonID looks at.
    [[nodiscard]] std::vector<ActivityCarRef> cars_of(ActivityTrainId train, bool check_once, ActivityWorld& world) const;

    std::shared_ptr<const formats::Activity> activity_;
    bool started_ = false;
    double now_ = 0.0;
    std::vector<EventState> events_;
    std::list<Script> scripts_;
    std::set<ActivityTrainId> trains_;      // the scenario's trains in play
    std::vector<std::pair<ActivityTrainId, ActivityTrainId>> renamed_; // AssignService, this update's: (was, is)
    std::map<ActivityTrainId, CarSet> tracked_; // StartWagonStateTracking
    const CarSet* checking_ = nullptr;          // CheckWagonState's cars while it looks
    std::vector<ActivityUncoupling> uncouplings_; // this update's (UncoupleCars)
    ActivityTrainId player_{};               // the player's train
    std::int32_t main_menu_ = -1;
    std::int32_t shown_menu_ = -1; // ShowActivityMenu's, open now (-1: the main one)
    // ModifyMenuItem: the items shown and allowed otherwise than the file has them.
    struct ItemState {
        bool visible = true;
        bool enabled = true;
    };
    [[nodiscard]] ItemState item_state(std::int32_t menu, const formats::ActivityMenuItem& item) const;
    std::map<std::pair<std::int32_t, std::int32_t>, ItemState> items_; // by (MenuID, MenuItemID)
    std::vector<std::pair<std::int32_t, std::int32_t>> choices_;      // menu items picked, for the next update
    std::vector<std::pair<std::int32_t, std::string>> closed_;       // messages closed (MsgID, button)
    Outcome outcome_ = Outcome::running;
    std::vector<Entry> journal_;
    std::vector<Window> windows_; // the first is shown
    std::string hint_;
    float hint_left_ = 0.0f;
    std::string notice_;
    float notice_left_ = 0.0f;
    bool journal_open_ = false;
    bool menu_open_ = false;
    std::set<std::string> not_run_;
    std::set<const formats::ActivityEvent*> fired_; // since the start or the load
};

} // namespace openrts::viewer
