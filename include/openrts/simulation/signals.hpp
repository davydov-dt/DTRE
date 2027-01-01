// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <openrts/formats/route_database.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/formats/signal_script.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train_route.hpp>

// The signals of a route as RTS runs them (docs/reverse/signals.md, plan in
// docs/signals.md): compiled scripts on a register VM, block_state and
// route_set on the track network, the per-train chain from the farthest to
// the nearest signal, and free-running heads. Runs on the 0.05 s train step.
namespace openrts::simulation {

class Train;

enum class SignalMode : std::uint8_t { normal = 0, shunt = 1, failed = 2, excluded = 3 };

// Who answers what a head shows (signal_reading.hpp reads the answers). The
// map: its signal script, and what stands in the script's place, a
// SignalOverride or the dispatcher's hold_aspect. openrts: openRTS's own
// signalling, by SignalSystem::answer(); the game gives it no head yet.
enum class SignalAnswerer : std::uint8_t { map = 0, openrts = 1 };

struct SignalHead {
    std::uint32_t object{};     // index into SignalSystem::objects()
    std::uint32_t sub_object{}; // the shape's sub-object (SignalUnit)
    std::uint32_t track_item{}; // TDB SignalItem
    const formats::SignalType* type = nullptr;
    const formats::SignalScript* script = nullptr;
    // Where it stands: the vector node, the offset and the travel direction
    // it protects (trains moving that way approach it).
    bool placed = false;
    std::uint32_t node{};
    double offset{};
    bool forward = true;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> links; // TrSignalDirs: junction, branch
    std::uint32_t features{}; // sig_feature bits (from the world SignalSubObj mask)

    // Script outputs and RTS head fields.
    float state{};
    float draw_state{};
    float enabled{};
    float speed = -1.0f; // m/s, -1 = none
    float mode{};        // SignalMode
    float flash_timer{}; // s
    SignalAnswerer answerer = SignalAnswerer::map; // SignalSystem::set_answerer

    [[nodiscard]] formats::SignalAspect aspect() const noexcept;
};

// A head that lights nothing now: no draw state, or one without lights (a
// mast's heads of the other ways at STOP on the "-new" types, "No"). The
// map and the line profile show it dark (2026-12-13).
[[nodiscard]] bool head_dark(const SignalHead& head);

// RTS SignalOverride (an activity outcome; later the dispatcher console),
// head +120: replaces what the head's script gives (0x499948). Unset fields
// are left to the script.
struct SignalOverride {
    std::optional<SignalMode> mode;
    std::optional<formats::SignalAspect> aspect;
    std::optional<int> draw_state; // -2: the type's draw state for the aspect
    std::optional<float> speed;    // m/s
};

// What openRTS's signalling says of a head it answers for.
struct SignalAnswer {
    formats::SignalAspect aspect = formats::SignalAspect::stop_and_proceed;
    int draw_state = -1;  // the number of the type's draw state, -1: dark
    float speed = -1.0f;  // m/s, -1 none
};

// RTS train flags read by the signal pass (0x508520). +7 bit 0 / bit 1: the
// mode the train's chain gives its heads, SHUNT or NORMAL (activities'
// SetSignalMode); +6 bits 0 / 1 / 2: distance, shunting and info heads count
// for the aspect the train obeys, when they are the object's lowest function.
struct TrainSignalSettings {
    std::optional<SignalMode> mode; // shunt or normal; none: the heads keep theirs
    bool obey_distance = false;
    bool obey_shunting = false;
    bool obey_info = false;
};

struct SignalObject {
    formats::WorldObjectPlacement placement; // the world Signal (shape, position, sub-objects)
    std::vector<std::uint32_t> heads;
};

// The RTS server's signals (rts_server.exe; docs/reverse/dispatcher.md,
// "Signal modes on the server"). Its signal objects, here signal units: the
// TDB signal items at one place of a vector node facing one way, in the
// order rts_server.exe builds its table (0x402F80: nodes in TDB order, their
// items in TrItemRefs order), which is the order of the route database's
// SignalUnits and the index of 0x4618. The dispatcher gives every unit a
// mode. Manual: its heads hold what they were given and run no script.
// Open: they run every step until a train passes the signal or its route
// ends. Automatic block: they always run. A running head sees `enabled` =
// the mode (RTS head +96) and the units ahead as the junctions stand (each
// unit's next signal, 0x40D1D8, renewed when a junction is thrown).
enum class UnitMode : std::uint8_t { manual = 0, open = 1, automatic = 2 };

// A unit's defaults from the route database (its SignalUnit, 0x41F39C):
// UnitFlags bit 2 open, else bit 4 automatic block, else manual at its
// DefaultAspect.
struct UnitDefaults {
    UnitMode mode = UnitMode::manual;
    formats::SignalAspect aspect = formats::SignalAspect::stop;
};

// The next signal a train obeys.
struct SignalAhead {
    bool valid = false;
    std::uint32_t object{};
    double distance{};
    formats::SignalAspect aspect = formats::SignalAspect::stop;
    float speed = -1.0f;
    // The obeyed head that gives the aspect (into SignalSystem::heads();
    // no_head: none), whose lights the driver sees (head_lights).
    static constexpr std::uint32_t no_head = 0xFFFFFFFFu;
    std::uint32_t head = no_head;
};

// What a signal light is seen as, by its LightsTab colour (hue and how
// white it is; the names differ between routes, the colours do not).
enum class LightColour : std::uint8_t { red, yellow, green, white, blue, other };
// None: a colour that lights nothing ("No Light": alpha 0; "Black Light").
[[nodiscard]] std::optional<LightColour> light_colour(const std::array<std::uint8_t, 4>& argb);

// A light a head shows now.
struct LitLight {
    LightColour colour = LightColour::other;
    std::array<std::uint8_t, 4> argb{};
    bool flashing = false;
    float height{}; // its Position's y: lights are listed top first
    bool stripe = false; // a green stripe: its row of lamps, listed as one
};
// The lights of `head`'s draw state as the signal is drawn (the head's
// draw state's DrawLights, their LightsTab colours), top first; lights of
// no colour left out. A row of three or more green lamps side by side is a
// green stripe, one light; an indicator's small whitish lamps on a head with
// lenses (a letter's) are no lights of it. Empty: a dark head, or one whose
// lights show nothing (an invisible marker's "No Light").
[[nodiscard]] std::vector<LitLight> head_lights(const SignalHead& head, const formats::SignalConfig& config);

// A signal mast's lamps for the invitation, by its heads' types (null ones passed over). The invitation
// is a lunar-white light, flashing: an entry signal's own lens for it, an exit or a route signal's
// shunting white.
//   train: a head of function NORMAL with a yellow or a green lamp, a train signal's (a shunting
//          signal has neither);
//   white: a white lens: a white lamp no smaller than half the head's largest red, yellow, green or
//          blue lamp (of the mast's, on a head with none of those). A route indicator's small whitish
//          lamps are not one. Whether an aspect of the type lights it is not asked: on the routes'
//          types RESTRICTING lights it on most heads and nothing on some that have the lens.
// A train signal without the white has nothing to show the invitation by: an additional entry signal
// from the wrong track is often yellow, red, yellow.
struct InvitationLamps {
    bool train = false;
    bool white = false;
    [[nodiscard]] bool missing() const noexcept { return train && !white; }
};
[[nodiscard]] InvitationLamps invitation_lamps(std::span<const formats::SignalType* const> types, const formats::SignalConfig& config);
// The white lens may stand apart from the mast's heads, a signal item of its own: RTS routes have such
// a head (T_Head_I: one white lamp, function DISTANCE) 1 to 7 m along the track from the mast's
// items, on the same vector node, facing the same way (the test installs, 2026-12-25). How far along
// the track it is looked for:
inline constexpr double invitation_head_reach = 10.0;
// `apart`, the head types of another signal at such a place, is `mast`'s white lens: it has no red,
// yellow, green or blue lamp, and a white one no smaller than half the mast's largest lens. A route
// indicator (small lamps) and a shunting signal (its blue lamp) are none.
[[nodiscard]] bool white_lens_apart(std::span<const formats::SignalType* const> mast, std::span<const formats::SignalType* const> apart,
                                    const formats::SignalConfig& config);
// The same of a mast's heads (indices into `all`, SignalSystem::heads()), a white lens standing apart
// counted to it: the placed heads of `all` on its first placed head's node, facing its way, within
// invitation_head_reach of it (those at one offset together, white_lens_apart).
[[nodiscard]] InvitationLamps invitation_lamps(std::span<const SignalHead> all, std::span<const std::uint32_t> heads, const formats::SignalConfig& config);

// A shunting signal by its lamps: a white lens with a blue or a red one, no yellow and no green on any
// head, the white one's head never at CLEAR (a covering signal's, "Светофор прикрытия", is). By the head's function it is not told: the routes' "Маневровый ... БС" (blue, white) are of
// function INFO or DISTANCE, "... КБ" (red, white) of NORMAL, none of SHUNTING (the test installs,
// 2026-12-25). It gives no ALSN codes.
[[nodiscard]] bool shunting_signal(std::span<const formats::SignalType* const> types, const formats::SignalConfig& config);

// A signal object along a train's way as RTS hands it to a locomotive DLL's
// ALSN (SignalsInfo, 0x508520): the strongest aspect of its heads of each
// function, which functions it has, and the speed the train obeys there.
struct SignalPosition {
    std::uint32_t object{};
    double distance{};
    // [0] NORMAL, [1] DISTANCE, [2] SHUNTING, [3] INFO (0 without a head of it).
    std::uint32_t aspect[4]{};
    std::uint32_t flags{}; // 1 normal, 2 distance, 4 shunting, 8 info (ts.h SignalsInfo::Flags)
    float speed = -1.0f;   // m/s
    bool shunting = false; // shunting_signal(): openRTS's КЛУБ's, not the DLLs'
};

// A train's leading end passed a signal object.
struct SignalPass {
    std::uint64_t train{};
    std::uint32_t object{};
    formats::SignalAspect aspect = formats::SignalAspect::stop;
    // RTS 0x41B4F4: STOP_AND_PROCEED is "passed red signal" (1), STOP is
    // "passed stop signal" (4).
    [[nodiscard]] bool at_danger() const noexcept { return aspect <= formats::SignalAspect::stop_and_proceed; }
};

struct SignalStats {
    std::size_t heads{};
    std::size_t chain_runs{};      // runs in train chains this step
    std::size_t free_runs{};       // free-running runs this step
    std::size_t always_run_heads{}; // heads that run every step: their last run read a local before writing it
    std::size_t without_script{};
    std::size_t unplaced{};        // heads whose TDB item is not on the network
};

class SignalSystem {
public:
    // `signals`: every world Signal of the route.
    SignalSystem(TrackNetwork& network, std::shared_ptr<const formats::SignalConfig> config,
                 std::shared_ptr<const formats::SignalScriptFile> scripts,
                 std::vector<formats::WorldObjectPlacement> signals);
    ~SignalSystem();
    SignalSystem(const SignalSystem&) = delete;
    SignalSystem& operator=(const SignalSystem&) = delete;

    // One step (after the trains moved): occupancy, train chains, then the
    // free-running heads whose inputs changed.
    void update(std::span<const Train* const> trains, double dt);
    // Before the trains step: a train placed that it has not run yet (one
    // just put down; a start's, its time held on the loading screen) taken
    // in at once by an update of no length (occupancy and the chains: no
    // time passing, no flashing, no dispatcher's run). `trains`: every
    // placed train, as update() takes them. Its first step then has its
    // signal ahead: until 2026-12-06 it had none, the DLLs' ALSN took "no
    // code" and the real code that came next as a change, the ЭПК's whistle
    // on every start (the 2ТЭ116 at a КЖ: the ЭПК 13 s after it). True: it ran.
    bool take_new(std::span<const Train* const> trains);

    [[nodiscard]] const std::vector<SignalHead>& heads() const noexcept { return heads_; }
    [[nodiscard]] const std::vector<SignalObject>& objects() const noexcept { return objects_; }
    [[nodiscard]] const formats::SignalConfig& config() const noexcept { return *config_; }
    [[nodiscard]] SignalAhead ahead(const Train& train) const;
    // The objects of the train's chain ahead of its front end (`front`) or
    // its rear end, nearest first. The rear one is known only for the
    // player's train (both ends run) or when the train leads with its rear.
    [[nodiscard]] std::vector<SignalPosition> positions(const Train& train, bool front) const;
    // Those ahead of its leading end (as its last step found it).
    [[nodiscard]] std::vector<SignalPosition> positions_ahead(const Train& train) const;
    // How far (m) beyond the train's front end (`front`), or behind its
    // rear end, the nearest car of another train stands on the way the
    // switches are set, within `reach` (as the last update found them;
    // none: no other train there). ALSN's codes come from the signal's end
    // of the block and the first wheels they meet shunt them: a train
    // standing between leaves an engine behind it without codes.
    [[nodiscard]] std::optional<double> other_train(const Train& train, bool front, double reach) const;
    // Passes since the last call.
    [[nodiscard]] std::vector<SignalPass> take_passes();
    [[nodiscard]] const SignalStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const std::vector<std::string>& messages() const noexcept { return messages_; }
    // Movement authority: the way reserved for a train on its path (its
    // reserved junctions, simulation::Dispatcher). Heads beyond it, and
    // those ahead of the end the path does not lead by, run with `enabled` 0
    // (RTS 0x508520: beyond the train's path or reservation end). A train
    // that does not run against its path looks along it, whichever end it
    // last moved by. No value: unlimited (a train without a path).
    void set_authority(std::function<std::optional<ReservedWay>(const Train&)> authority);
    // The player's train (RTS train types 1 and 4). RTS runs the signals
    // ahead of both its ends every step, whichever way it moves or when it
    // stands (0x508520: the front pass and the rear pass). Other trains: the
    // end they last moved towards. No function: no player train.
    void set_player(std::function<bool(const Train&)> is_player);
    // Overrides by head; the head runs again at the next step.
    void set_override(std::uint32_t head, const SignalOverride& value);
    void clear_override(std::uint32_t head);
    [[nodiscard]] const SignalOverride* override_of(std::uint32_t head) const;
    // Who answers for a head: the map unless told otherwise. A head of
    // openRTS's signalling keeps what answer() said last: its script does not
    // run, no override and no hold_aspect changes it (a unit all of whose
    // heads are openRTS's does not take a held aspect at all); trains, the
    // scripts of the signals before it and every reader see it as any other.
    // Back to the map it runs again: at the next step, and with set_dispatched
    // at once, by its unit's mode (set_unit_mode: an aspect held before is not
    // held again).
    void set_answerer(std::uint32_t head, SignalAnswerer who);
    // What openRTS's signalling shows on a head of its own. False: the head
    // is the map's, nothing changed.
    bool answer(std::uint32_t head, const SignalAnswer& value);
    // A train's signal flags (by train id); default: none set.
    void set_train_settings(std::uint64_t train, const TrainSignalSettings& settings);
    [[nodiscard]] TrainSignalSettings train_settings(std::uint64_t train) const;
    // Debug/test: run every head every step instead of only changed ones.
    void set_full_evaluation(bool on) noexcept { full_evaluation_ = on; }
    // block_state / route_set of a head right now (debug panel). They walk the
    // track with the step's own notes: one thread at a time, as update().
    [[nodiscard]] int block_state(std::uint32_t head, int mask = 0) const;
    [[nodiscard]] int route_set(std::uint32_t head, int mask = 0) const;
    // Locals of a head's script (shared by every head of that type).
    [[nodiscard]] std::vector<std::pair<std::string, float>> locals(std::uint32_t head) const;

    // Whether the head's last run read a local before writing it.
    [[nodiscard]] bool reads_stale(std::uint32_t head) const;

    // The RTS server's way (UnitMode): on, the signal units are made, every
    // one manual, its heads run once with `enabled` 0, holding what that
    // gives (0x402F80; mostly STOP), and from then on update() runs the units
    // by their modes instead of the trains' chains and the free-running
    // heads (ahead(), positions() and passes stay empty). Defaults are
    // applied by restore_defaults. Off: back to the game's way.
    void set_dispatched(bool on);
    [[nodiscard]] bool dispatched() const noexcept { return dispatched_; }
    [[nodiscard]] std::size_t unit_count() const;
    // A unit's TDB signal items (in TrItemRefs order) and its heads here.
    [[nodiscard]] const std::vector<std::uint32_t>& unit_items(std::uint32_t unit) const;
    [[nodiscard]] const std::vector<std::uint32_t>& unit_heads(std::uint32_t unit) const;
    // Where rts_server.exe keeps a unit (its first head's place, which the
    // route database's SignalUnit Position names, 0x41F418): the first
    // item's position; but an item facing the other way at a place whose
    // other direction began a unit before it on the node is moved 20 m
    // along the track (0x402F80), and that place is written. Then both
    // ways along the node are given (which way it moves is not read).
    [[nodiscard]] std::vector<TrackPoint> unit_places(std::uint32_t unit) const;
    // The unit of TDB signal item `item`.
    [[nodiscard]] std::optional<std::uint32_t> unit_of_item(std::uint32_t item) const;
    [[nodiscard]] UnitMode unit_mode(std::uint32_t unit) const;
    // The unit's aspect (RTS +0): the strongest of its heads of its lowest
    // function.
    [[nodiscard]] formats::SignalAspect unit_aspect(std::uint32_t unit) const;
    // The dispatcher chose its aspect (RTS +17): a route does not open it.
    [[nodiscard]] bool unit_pinned(std::uint32_t unit) const;
    // An aspect is held on it (hold_aspect): no script of it runs.
    [[nodiscard]] bool unit_held(std::uint32_t unit) const;
    // The unit whose aspect its scripts read as the next train signal's
    // (next_sig_lr of NORMAL) as the junctions stand; nothing: none ahead.
    [[nodiscard]] std::optional<std::uint32_t> unit_next(std::uint32_t unit) const;
    // A mode (the console's "open" / "automatic block", a route, a type's
    // switch): its heads run at once with it (0x40CD40); manual then holds
    // what they give with `enabled` 0. Unpins it. A manual unit that only
    // repeats (no NORMAL or SHUNTING head) does not hold that: update()
    // runs it on with `enabled` 0 when the signal ahead changes, till an
    // aspect is held on it (hold_aspect).
    void set_unit_mode(std::uint32_t unit, UnitMode mode);
    // Manual at `aspect` (0x40C714): its heads run once with `enabled` 0,
    // then the first head of its lowest function whose type has the aspect
    // shows it (its draw state and speed) and its other heads go dark; when
    // none has it, every head takes the aspect with the type's draw state
    // for it, else for STOP, else for STOP_AND_PROCEED. `pinned`: the
    // dispatcher picked it. Held till its next mode (set_unit_mode,
    // restore_defaults): no script of it runs meanwhile.
    void hold_aspect(std::uint32_t unit, formats::SignalAspect aspect, bool pinned);
    // openRTS's signalling answers for a head of it (set_answerer): a zone of the route, docs/signalling-file.md.
    // Its mode still counts for the heads that keep their scripts (a route indicator).
    [[nodiscard]] bool unit_lit(std::uint32_t unit) const;
    void set_defaults(std::uint32_t unit, const UnitDefaults& defaults);
    [[nodiscard]] std::optional<UnitDefaults> defaults(std::uint32_t unit) const;
    // Back to its defaults (0x41F39C); a unit without any keeps its state.
    void restore_defaults(std::uint32_t unit);
    // "Задать как умолчания" (0x4499F0): every unit's defaults become its
    // mode and aspect now.
    void set_defaults_from_state();
    // SignalTypeShownAsNormal (the route database, the console's "Отображать
    // как поездной" by type): heads of such a type count for their unit's
    // aspect besides those of its lowest function, at the step's runs
    // (0x40CBB4; type flag 0x100). `type`: its sigcfg name, case ignored.
    void set_shown_as_normal(std::string_view type, bool on);
    [[nodiscard]] bool shown_as_normal(const formats::SignalType& type) const;
    // Their sigcfg names as written there.
    [[nodiscard]] std::vector<std::string> shown_as_normal_types() const;
    // Open units that went back to manual since the last call because a
    // train's leading end reached them (0x45A1DC).
    [[nodiscard]] std::vector<std::uint32_t> take_closed();

    struct Impl; // internal (public only for the implementation's helpers)

private:
    void dispatch_step(std::span<const Train* const> trains, double dt);
    void run_unit(std::uint32_t unit, bool step = false);
    void build_units();
    void build_chains();
    bool dispatched_ = false;
    std::unique_ptr<Impl> impl_;
    std::shared_ptr<const formats::SignalConfig> config_;
    std::shared_ptr<const formats::SignalScriptFile> scripts_;
    std::vector<SignalHead> heads_;
    std::vector<SignalObject> objects_;
    std::vector<std::string> messages_;
    SignalStats stats_;
    bool full_evaluation_ = false;
};

// Where rts_server.exe keeps a signal item it moves (0x402F80: the first
// item facing the other way at a place a unit began before it on its node,
// SignalSystem::unit_places): from where 0x429BB4 finds it on node
// `node_index`, 20 m along the track; nothing when it is not found there.
// Past the node's end it walks on as the junctions lie, on `walk_on` (the
// same network, which a traveller needs mutable); without, nothing: the
// geometry alone is read, safe beside a thread changing the junctions.
[[nodiscard]] std::optional<TrackPoint> rts_moved_place(const TrackNetwork& network, std::uint32_t node_index, const formats::TrackItem& item,
                                                       TrackNetwork* walk_on = nullptr);
// The places those 20 m may end at by the track's shape alone, past a switch
// by every branch of it: one within the node, none where the track ends.
[[nodiscard]] std::vector<TrackPoint> rts_moved_places(const TrackNetwork& network, std::uint32_t node_index, const formats::TrackItem& item);

// rts_server.exe's signal objects (0x402F80; docs/reverse/dispatcher.md,
// "Signal modes on the server") from the TDB alone, as SignalSystem's units
// are made (set_dispatched): per vector node in TDB order, per signal item in
// its TrItemRefs order, one for the first item of each place (offset) and
// direction, holding every signal item of the node there facing that way.
// The route database's SignalUnits are written in this order. A mast with
// heads of both ways (a shunting signal and the white marker of the other
// way on one post) is two objects.
struct RtsSignalObject {
    std::vector<std::uint32_t> items; // its TDB signal items, in TrItemRefs order
    std::uint32_t node{};             // its vector node (TrackNode index)
    // Its first item is the first one at a place facing the other way from
    // an object begun before it there: 0x402F80 keeps it 20 m along the
    // track (rts_moved_place), and the console writes that place.
    bool moved = false;
};
[[nodiscard]] std::vector<RtsSignalObject> rts_signal_objects(const formats::TrackDatabase& database);
// Where rts_server.exe keeps an object (0x41F418 reads it): its first item's
// place, moved 20 m when `moved` (`walk_on` as rts_moved_place takes it);
// nothing when that is not found.
[[nodiscard]] std::optional<TrackPoint> rts_object_place(const TrackNetwork& network, const RtsSignalObject& object,
                                                        TrackNetwork* walk_on = nullptr);
// 0x449C68: the route database's SignalUnits on the objects (`places` by
// object, as rts_object_place gives them): the file's units in order (as
// many as there are objects), each to the object of its own index when that
// has as many items (NumSigItems) and stands at its Position (tile and x, y,
// z within 0.2 m), else to the first object standing there; a later unit
// taking an object replaces the earlier. By object: the unit's index, -1 none.
[[nodiscard]] std::vector<std::int32_t> rts_signal_records(const std::vector<RtsSignalObject>& objects,
                                                           const std::vector<std::optional<TrackPoint>>& places,
                                                           const formats::RouteDatabase& database);
// Those objects with the route database's units on them: by object its
// place and its unit's index (-1 none): rts_signal_records, then openRTS's
// own for the named units still without an object (rts_signal_name_items).
struct RtsObjectUnits {
    std::vector<RtsSignalObject> objects;
    std::vector<std::optional<TrackPoint>> places;
    std::vector<std::int32_t> units;
};
[[nodiscard]] RtsObjectUnits rts_object_units(const TrackNetwork& network, const formats::RouteDatabase& database, TrackNetwork* walk_on = nullptr);
// The signals' names ("литеры") as rts_server.exe's console has them: each
// named SignalUnit on its object (rts_signal_records), then openRTS's own,
// a named unit still without one on the nearest object without a unit whose
// place is within 3 m of its Position (a place computed a little off; a
// moved object's 20 m running over a switch: by any branch of it). By
// SignalUnit (the database's index): its object's TDB signal items, the
// name belonging to every one of them; empty for a unit without a name or
// an object. Until 2026-12-13 the names went by the TDB items' own places
// and else the nearest item within 30 m: a moved object's name (20 m off
// its signal) went to the signal nearer to it (testers: on Uspensk М26
// shown at М28, М28 at М30, М3 of a mast with the other way's marker lost).
[[nodiscard]] std::vector<std::vector<std::uint32_t>> rts_signal_name_items(const TrackNetwork& network, const formats::RouteDatabase& database,
                                                                           TrackNetwork* walk_on = nullptr);
// The same by TDB signal item: the name of the unit it belongs to.
[[nodiscard]] std::map<std::uint32_t, std::string> rts_signal_names(const TrackNetwork& network, const formats::RouteDatabase& database,
                                                                   TrackNetwork* walk_on = nullptr);
// A world signal's name from its heads' (`item_names` by TDB item, as
// rts_signal_names gives them): the different ones in head order joined by
// " / " (a gantry over several tracks, a mast named both ways); empty when
// no head has one.
[[nodiscard]] std::string signal_object_name(const SignalSystem& signals, std::uint32_t object, const std::map<std::uint32_t, std::string>& item_names);
// openRTS: where a signal's name hangs over the track, beside its own mast:
// `item` (its place on the track, `heading` along it) moved along the track
// to the mast. The two masts of a joint may stand crosswise, each beside the
// other one's place, and a name over its place hung at the other mast
// (testers 2026-12-28: Pavlovsk's Околицы, М44 and М46). A mast further than
// 25 m along the track is not followed.
[[nodiscard]] formats::RoutePosition signal_name_place(const formats::RoutePosition& item, float heading, const formats::RoutePosition& mast);

} // namespace openrts::simulation
