// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Script mods running on one side (docs/mods-api.md): one Luau state per
// side, each mod in its own environment, its files read from the mod
// itself. Stage 1, "the base": loading and require, MOD, util (log, timers,
// JSON5, units), time, events and commands at their core, Vector and
// Location, the reflection's handles, the sandbox and its limits.
//
// The server's tick (§2): the embedder calls slot() in the inputs phase,
// then apply(1, world) for the commands of phase 1, later apply(3) and
// apply(4) in theirs. Single threaded: everything here runs on the thread
// that steps the world (the game thread); train islands' own Luau (protocol
// v2's step 4, a VM per train) will not share this state (§2.8).

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <openrts/mods/catalog.hpp>
#include <openrts/mods/objects.hpp>
#include <openrts/mods/view.hpp>
#include <openrts/mods/world_data.hpp>

struct lua_State;

namespace openrts::reflect {
struct TypeInfo;
struct Member;
struct Method;
struct Event;
} // namespace openrts::reflect

namespace openrts::mods {

enum class Side : std::uint8_t { server, client };
[[nodiscard]] const char* to_string(Side side) noexcept;

// Why a command was refused (§2.4).
enum class Refusal : std::uint8_t { none, rights, stale, conflict, rule, limit };
[[nodiscard]] const char* to_string(Refusal refusal) noexcept;

// A command's argument and a value a person or a mod set.
using Argument = std::variant<std::monostate, bool, double, std::string>;

// A change of the simulation's state a mod asked for (§2.3, §4.5): applied
// by its owner in its phase of the tick, checked for rights, staleness and
// conflicts.
struct Command {
    std::uint64_t id{};
    std::string mod;       // the mod that made it
    int phase = 1;         // the phase that applies it: 1, 3 or 4
    std::string kind;      // "time.set_time_of_day", "time.set_speed", "time.set_paused", "field.set"
    std::string target;    // the thing it changes ("time.speed", "Object 12 range"): one command a tick on it
    std::string label;     // that thing in words for a refusal ("the clock's speed"), English, through tr()
    std::vector<Argument> arguments;
    std::uint64_t tick{};  // the snapshot's tick it was made on
    std::optional<std::uint64_t> version; // the version of its target then (staleness)
};

struct Outcome {
    bool ok = true;
    Refusal refusal = Refusal::none;
    std::string reason; // in the game's language
    // What it made, Command.Result's handle: its kind ("Train", "Segment")
    // and id; empty: nothing.
    std::string result_kind;
    std::uint64_t result{};
};

// The owner of what the commands change: the server's session (its time and
// pause, stage 1), later the islands and the interlocking.
class World {
public:
    virtual ~World() = default;
    // The version of a command's target now (staleness); nullopt: none kept.
    [[nodiscard]] virtual std::optional<std::uint64_t> version(const Command& /*command*/) const { return std::nullopt; }
    // A command that passed the host's checks: the owner's own rules, then the change.
    virtual Outcome apply(const Command& command) = 0;
};

// The world as a mod reads it: on the server the end of the last tick, the
// same for every mod in the slot; on the client what it has from the server.
struct Snapshot {
    std::uint64_t tick{};
    double now{};          // s of game time since the session began
    double time_of_day{};  // s since midnight
    bool paused = false;
    double speed = 1.0;    // the clock's pace, 1..3600
};

// The sandbox's limits (§1.6).
struct Limits {
    // A mod's code has three budgets, each for its own purpose.
    //
    // 1. Operations: the safe points Luau passes in the mod's code (a call,
    // a return, a loop's round), counted, not timed. The count is the same
    // on any computer at any load, so it alone decides what the game does
    // next: a call stopped, the rest of a tick's work left for the next
    // tick, a car's Tick skipped.
    std::uint64_t call_ops = 10'000'000;        // one call: stopped with an error, the mod paused
    std::uint64_t main_file_ops = 50'000'000;   // a mod's main file: the mod is not loaded
    std::uint64_t tick_most_ops = 500'000;      // server: the rest of its slot's work waits a tick
    // 2. The processor's time of the game's thread in the mod's code
    // (core/thread_time.hpp; what the system gave to other programs is not
    // counted): the load the mod puts on the computer. A guard, never part
    // of a normal run.
    double tick_average_ms = 2.0;               // server: a warning, then the mod is paused
    double frame_average_ms = 1.0;              // client: a warning, then timers and Frame every other frame
    double average_window = 5.0;                // real s the averages are taken over (not the game's clock: it may run 3600×)
    // 3. Real time: one call that hangs (a watchdog apart from both): the
    // call is stopped, the mod paused.
    std::chrono::milliseconds hang{5000};
    std::size_t memory = 64u << 20;             // bytes of a mod's state
    std::size_t commands = 256;                 // a mod's commands a tick
    std::size_t timers = 4096;                  // a mod's timers at once
    std::size_t connections = 4096;             // a mod's event handlers at once
    double log_lines_per_s = 50.0;              // a mod's lines to the journal a second (200 at once); the rest counted
    // Stage 3, at a player (§1.6): a mod's documents and screens open at
    // once (an error), its sounds at once (the oldest stops), its debug
    // lines and labels a frame (the rest not drawn), its keys (an error).
    std::size_t documents = 16;
    std::size_t screens = 8;
    std::size_t sounds = 32;
    std::size_t debug_shapes = 4096;
    std::size_t keys = 32;
    // Stage 6: a mod's lights at once (render.Light; an error past it).
    std::size_t lights = 64;
    std::size_t nodes = 1024; // Visual:Node's posed nodes a mod
    std::size_t animators = 256; // anim.Of's a mod
    std::size_t materials = 64; // render.MaterialParam's objects and cars a mod
    std::size_t post_effects = 4; // render.PostEffect's a mod (a server's mods: none)
    std::size_t targets = 8;      // render.Target's images a mod (2048 px each way at most)
    std::size_t post_shaders = 4; // render.PostEffect "Shader" passes a mod (a server's mod too)
    std::size_t target_places = 16; // the images each is shown over
    // The server: a mod's forms open at once, all players together (an error).
    std::size_t forms = 256;
    // Stage 5 (§1.6): a car's mods' components' Tick, operations on average
    // a car (over the last 64 ticks or frames): over it that car's skip a tick.
    double car_tick_ops = 10000.0;
    // A mod's Component:Emit a tick (an error past it).
    std::size_t emits = 256;
};

// A server's mods at a player (§1.6): half of each limit of the player's
// own mods for what they show and play.
[[nodiscard]] Limits servers_mods_limits(Limits limits = {});

enum class ModState : std::uint8_t { running, paused, failed };

struct ModError {
    std::string text;  // "server/main.luau:42: ...", with its stack
    std::size_t count = 1;
};

// A breakpoint of the mods' debugger (stage 6, ModHost::set_breakpoint).
struct ModBreakpoint {
    std::string mod, file;                // the file as a path in the mod, lower case
    int line{}, asked{};                  // the line Luau took (the first with code from the one asked)
    std::uint64_t hits{};
    std::vector<std::string> stack;       // the last pass's: "file:line in function", innermost first
    std::vector<std::pair<std::string, std::string>> locals; // its innermost frame's, as text
    double at{};                          // when (steady clock seconds), 0 never
};

// A mod as the "Scripts" window and the console show it.
struct ModStatus {
    std::string id, name, version, api;
    std::string from;               // where it was found
    std::vector<Permission> permissions;
    ModState state = ModState::running;
    std::string why;                // failed or paused: why
    double average_ms = 0.0;        // the processor's ms a tick (server) or a frame (client), over the last window
    double last_ms = 0.0;           // the last tick's or frame's
    std::uint64_t last_ops = 0;     // its operations in the last tick or frame
    std::size_t memory = 0;         // bytes
    std::size_t commands = 0;       // made in the last tick
    std::size_t timers = 0;
    std::size_t connections = 0;
    std::size_t error_count = 0;
    std::vector<ModError> errors;   // each error once, the latest last
    std::vector<std::pair<std::string, std::string>> debug; // util.Debug's values
    std::vector<std::string> lines; // its last journal lines
    std::vector<Setting> settings;  // mod.json5's settings as set now (the settings' window)
    std::size_t reloads = 0;        // versions loaded since the first (§9.3)
    std::string reload_note;        // the last reload: done, or why the old version runs on
    // Stage 5: its components on cars now, the cars' Ticks skipped over
    // their time (Limits::car_tick_ms).
    std::size_t car_components = 0;
    std::uint64_t car_ticks_skipped = 0;
    // Stage 6: its breakpoints (the debugger).
    std::vector<ModBreakpoint> breakpoints;
};

// A reload's outcome (ModHost::reload): the mods reloaded (the one asked
// for, then those depending on it) and what each one's reload said.
struct ReloadResult {
    bool ok = false;                // the mod asked for runs its new version
    std::string message;            // in the interface language, one line a mod
    std::vector<std::string> reloaded;
    std::string failed;             // the mod whose new version did not load (empty: none)
    std::string why;                // why, its first line
};

enum class LogLevel : std::uint8_t { info, warning, error };

// A kind of thing mods get handles of (§4.2): one handle per thing, by its
// lasting id; its declared fields by the reflection. Stage 1 builds the
// core; trains, cars, objects and players register theirs at their stages.
struct HandleKind {
    std::string name; // "Object", "Train": typeof, messages
    // The thing behind an id, null once it is gone ("the object is deleted").
    std::function<void*(std::uint64_t id)> find;
    // Its description: its fields by name, checked when written.
    std::function<const reflect::TypeInfo*(std::uint64_t id)> type;
    // Its fields are the server's state: a client's write is an error, the
    // server's mods write them by commands applied in phase 1. False: the
    // side's own (a client's view objects), written at once.
    bool server_state = true;
    // What a server's mod needs in its mod.json5 to write the fields.
    Permission permission = Permission::world;
    // A field's change counter (a "set field" made before it changed is stale); null: none kept.
    std::function<std::uint64_t(std::uint64_t id, const reflect::Member& field)> version;
    // Told after a field was written (a command applied, a side's own write
    // at once), with the value it had (marks it changed for the network,
    // stage 4's FieldChanged).
    std::function<void(std::uint64_t id, const reflect::Member& field, const reflect::Value& old)> changed;
    // A thing of this kind the side owns although the kind is the server's
    // (stage 4: a client's own view objects): its fields written at once.
    std::function<bool(std::uint64_t id)> own;
    // Members of its own before the fields (stage 2's trains, switches ...):
    // pushes h.<key> on `state` and gives 1, or 0 when it has none so named.
    std::function<int(lua_State* state, std::uint64_t id, std::string_view key)> get;
    // A method h:<name>(...), its arguments from 2 on: its results' count, or
    // -1 when it has none so named.
    std::function<int(lua_State* state, std::uint64_t id, std::string_view name)> call;
    // A member of its own written (stage 3's documents: Visible, an
    // element's InnerRml), the value at 3: true when it took it.
    std::function<bool(lua_State* state, std::uint64_t id, std::string_view key)> set;
    // The mod's own (stage 5: a car's component of its class): its fields
    // written without `permission`.
    std::function<bool(std::uint64_t id, std::string_view mod)> mine;
    // What every thing of the kind has by its description besides the
    // fields of `type`: its methods (h:Name(...), reflect::Method) and its
    // events (h.Name:Connect, reflect::Event). A thing's own type's methods
    // and events are found after these. A method is called by values (its
    // side checked; one that changes the state is a command with the rules
    // of a field's write) or as the host bound it (ModHost::bind_method).
    const reflect::TypeInfo* described = nullptr;
    // Told after a method that changes the state was called by values (a
    // command applied, a side's own at once): marks the thing changed.
    std::function<void(std::uint64_t id, const reflect::Method& method)> called;
};

class ModHost;

// Single player's two sides reloaded as one (§9.3): the mod and those
// depending on it made aside on every host that has it; all switch when
// every one loaded, else none does and the old versions run on, each told
// which side and mod failed. The hosts in their order (the server side
// first).
ReloadResult reload_together(const std::vector<ModHost*>& hosts, std::string_view id, bool keep_state = true);

// The measurement of stage 1 (docs/mods-api.md §4.3): a host made after
// this call makes `Vector` a frozen table with a metatable instead of a
// userdata. The tests' bench only.
void use_table_vectors(bool on) noexcept;

class ModHost {
public:
    explicit ModHost(Side side, Limits limits = {});
    ~ModHost();
    ModHost(const ModHost&) = delete;
    ModHost& operator=(const ModHost&) = delete;

    [[nodiscard]] Side side() const noexcept;

    // Where the journal's lines go: the mods' util.Log and print, their
    // errors, the engine's notes about them ("mod station_auto: ..."), in
    // the interface language. Without one they go to std::cout.
    void set_log(std::function<void(LogLevel, const std::string& line)> log);

    // A described type components.Types() and Describe() list (the scene's
    // components are there from the start); `name` overrides its own.
    void add_type(const reflect::TypeInfo& type, std::string name = {});
    // A car's data as described (simulation/car_data.hpp: "CarData" and its
    // "EngineData"; §6.5): car:GetData and SetData check a path by them, and
    // components.Describe lists them and the types they are made of. The
    // engine gives them: the host itself knows no car.
    void set_car_data_types(const reflect::TypeInfo& car, const reflect::TypeInfo& engine);
    // The server's: the fields set for a car alone, as they stand now (a
    // JSON5 object, the files' paths → values; "{}": none). Kept on the car
    // as its "CarDataSet" component, which the players near it are sent as
    // any component (the changed ones only).
    // `by`: who set them ({ path: mod's id }; "{}" nobody named).
    void car_data_changed(std::uint64_t car, const std::string& fields, const std::string& by = "{}");
    // A player's side: what the server set for the cars alone, as it sent
    // it (their "CarDataSet" components): the game sets the same on the
    // trains it computes itself, and shows who set what.
    struct CarDataSetInfo {
        std::uint64_t car{};
        std::string fields, by;
    };
    [[nodiscard]] std::vector<CarDataSetInfo> car_data_sets() const;
    // The server's: a train about to be made (trains.Spawning): the mods'
    // handlers called now, in the load order, with its draft; they read and
    // set its cars' data (the permission `cardata`), Spawn fields too. The
    // draft is theirs only inside this call. Not from inside a mod's call.
    void train_spawning(TrainDraft& draft);
    // A kind of handle; its index for push_handle.
    int add_handle_kind(HandleKind kind);
    // A thing's handle on the stack of `state` (a module's function): one
    // per thing, so == and table keys work.
    void push_handle(lua_State* state, int kind, std::uint64_t id);
    // A thing gone: its handle errors from now on and its mods' tables go.
    void forget(int kind, std::uint64_t id);
    // A kind's index by its name ("Train"); -1 none.
    [[nodiscard]] int handle_kind(std::string_view name) const noexcept;
    // A described method that values do not carry (it takes or gives
    // handles, tables), bound to the host's own function: the handle at 1
    // of `state`, its arguments from 2 on; gives its results' count. Its
    // side is checked by the description before the call. False: the type
    // has no method so named (snake_case, as described).
    bool bind_method(const reflect::TypeInfo& type, std::string_view name, std::function<int(lua_State* state, std::uint64_t id)> call);
    // A described event of a thing fired (`kind` has it in `described` or in
    // the thing's type; snake_case): its handlers called with what `push`
    // puts on their thread (its count). Nothing when nobody listens.
    void fire_event(int kind, std::uint64_t id, std::string_view event, const std::function<int(lua_State* state)>& push);

    // Stage 2 (docs/mods-api.md §6.3, §6.5-§6.9): the world the modules
    // trains, track, players and world read (kept by the caller; null: an
    // empty world). Read once a slot or frame.
    void set_world_data(WorldData* data) noexcept;
    // `net`'s events leaving this side (single player: into the other
    // host's receive; a network game: none yet, they are dropped and told
    // once). The server's are sent in the outputs phase (end_tick()).
    void set_net(std::function<void(NetMessage message)> send);
    // An event from the other side: handled at the next slot (the server,
    // checked against its MaxSize and MaxRate) or frame (the client).
    void receive(NetMessage message);
    // A player gone: his net budget and queue dropped.
    void player_left(std::uint64_t player);
    // The outputs phase (§2.2, phase 5): the events the mods fired this tick
    // sent, each player's within his 64 KB a second (the rest waits).
    void end_tick(double real_dt);
    // Where storage keeps its things; storage.Save read now for the mods
    // loaded later (call it before load()).
    void set_storage(StorageOptions options);
    // storage.Save and storage.Player written now (the autosave, the stop;
    // also at unload()); the files storage.Server queued are written by its
    // own thread.
    void save_storage();
    // Stage 3 (docs/mods-api.md §6.10 - §6.13): what a player's mods show,
    // play and listen to (null: ui, sound, input and render are an error),
    // and the server's forms (null: ui.ShowTo refused). Kept by the caller,
    // alive until the host is unloaded: unloading closes the mods' documents.
    void set_view(View* view) noexcept;
    void set_forms(Forms* forms) noexcept;
    // A server's mods' client parts at a player (§1.4): their documents say
    // so (DocumentSpec::servers).
    void set_servers_mods(bool on) noexcept;
    // Stage 4 (docs/mods-api.md §6.3, §6.4): the world's objects. The
    // server: each player's share of its networked objects, packed (their
    // changes since he was last sent them; the whole of those new to him),
    // made in end_tick() and given to `send` (a network game: the message
    // world_objects; single player: the player's host's receive_objects).
    void set_objects_out(std::function<void(std::uint64_t player, std::string body)> send);
    // The client: what the server sent of its objects, applied at the next
    // frame (their components' Start and FieldChanged there too).
    void receive_objects(std::string body);
    // The client: the server gone, its objects dropped (the next frame).
    void server_objects_gone();
    // The client: the server's objects as this side has them, packed as the
    // server sends them: a host made anew in their place takes them
    // (receive_objects).
    [[nodiscard]] std::string server_objects_state() const;
    // The client: the objects with a model as the game draws them.
    [[nodiscard]] std::vector<DrawnObject> drawn_objects() const;
    // How the ones the mods animate are (anim.Of, §1.20): the game's news of
    // them, after each frame it drew; their events are fired at the next one.
    void animations_said(std::vector<AnimationNews> news);
    // Stage 6, the debugger (docs/mods-api.md §1.14): a breakpoint at a
    // line of a mod's file never stops the game; each pass records the
    // stack and the innermost frame's locals (a snapshot), the mod running on.
    using Breakpoint = ModBreakpoint;
    // Sets one: the line it took; nullopt and why (no such mod or file, no code there).
    std::optional<int> set_breakpoint(std::string_view mod, std::string_view file, int line, std::string& error);
    // Clears one (line 0: all of that file); false when there was none.
    bool clear_breakpoint(std::string_view mod, std::string_view file, int line);
    void clear_breakpoints();
    [[nodiscard]] std::vector<Breakpoint> breakpoints() const;
    // The same as one JSON5 request and answer (an MCP tool, the server's
    // console): {command: "status" | "breakpoints" | "break" | "unbreak" |
    // "run", mod, file, line, code}; `may_change` false allows status and
    // breakpoints only.
    [[nodiscard]] std::string command(std::string_view request, bool may_change);
    // The client: the mods' lights (render.Light, stage 6) as the game adds
    // them to the scene this frame.
    [[nodiscard]] std::vector<DrawnLight> drawn_lights() const;
    // The cars' looks the mods changed (car.Visual:Node, render.MaterialParam), at a player.
    [[nodiscard]] std::vector<DrawnCar> drawn_cars() const;
    // Their post effects in one (render.PostEffect), at a player.
    [[nodiscard]] DrawnPost drawn_post() const;
    // The mods' shader passes (render.PostEffect "Shader"), on and checked.
    [[nodiscard]] std::vector<DrawnPostShader> drawn_post_shaders() const;
    // The game could not draw one (the GPU's check refused it, blocked, too
    // slow, off by the player's setting): its Error and its mod's journal.
    void shader_failed(std::uint64_t id, const std::string& why);
    // The world's objects now (the client's: the server's it has and its own).
    [[nodiscard]] std::size_t object_count() const noexcept;
    // An engine module of a later stage, require("@openrts/<name>"): `open`
    // pushes its table on `state` (made once, then frozen).
    void add_module(std::string name, std::function<void(lua_State* state)> open);

    // Loads the mods in the order given (load_order()): each one's
    // shared/main.luau, then server/main.luau or client/main.luau. One that
    // fails is told and left out, and so is a mod depending on it. Commands
    // its main file makes are applied in the first tick.
    void load(std::vector<ModSource> mods, const Snapshot& world);
    // MOD.Unloading, then every mod let go (also the destructor's).
    void unload();

    // The server's tick, the mods' slot of phase 1 (§2.2): the events of the
    // last tick (commands finished, the pause changed, settings), then, not
    // paused, the timers due and time.Step(dt) (dt: game seconds).
    void slot(const Snapshot& world, double dt);
    // Something a person (the console, a dispatcher) changed this tick
    // before the mods: a mod's command setting it otherwise is a conflict
    // naming `who` (§2.5).
    void changed_by(std::string target, std::string who, Argument value);
    // The mods' commands of `phase` in the order of §2.5 (the mods in the
    // load order, each one's in the order made), each checked for staleness
    // and conflicts, then applied by `world` (a field's by the host).
    void apply(int phase, World& world);

    // The client's frame (§2.6): events, timers, time.Frame(dt) (dt: real seconds).
    void frame(const Snapshot& world, double dt);

    [[nodiscard]] std::vector<ModStatus> status() const;

    // Native modules (docs/mods-api.md, "Native modules"): a mod's own DLLs,
    // require("@native/<name>"). A DLL is a program with the whole
    // computer's rights, so one is loaded only from a mod installed by hand
    // in MODS_OPENRTS, only with `enabled` set and only when its file's
    // SHA-256 is among `allowed`. A host of a server's mods at a player
    // (set_servers_mods) never loads what the server sent: it looks for the
    // module in the player's own copy of that mod under `installed`.
    struct NativePolicy {
        bool enabled = false;
        std::vector<std::string> allowed; // the confirmed files' SHA-256, lower-case hex
        std::filesystem::path installed;  // the player's MODS_OPENRTS folder (a servers' host)
        std::filesystem::path shadow;     // where the loaded copies go; empty: the system's temporary folder
    };
    enum class NativeState : std::uint8_t {
        loaded,      // runs now
        allowed,     // confirmed, not required yet (or its mod is not running)
        unconfirmed, // found; its hash is not among the confirmed ones
        off,         // found; native modules are off
        missing,     // no such file (a server's mod's: not installed by the player)
        refused,     // not from MODS_OPENRTS, not a module, another API version, its open() failed
    };
    struct NativeModule {
        std::string mod, name;
        std::string file; // where it is (or was looked for)
        std::string hash; // SHA-256 of the file, lower-case hex; "" when not read
        NativeState state = NativeState::refused;
        std::string why;  // not loaded: why, in the interface language
    };
    // The rules; set again (a file confirmed, the setting switched) the list
    // is checked anew. A module already loaded runs on until its mod is
    // reloaded or closed.
    void set_native(NativePolicy policy);
    // Every module the loaded mods name, in the load order.
    [[nodiscard]] std::vector<NativeModule> native_modules() const;
    // The admin's: a paused mod's handlers, timers and Step stand.
    bool pause(std::string_view id, std::string reason = {});
    bool resume(std::string_view id);
    // A setting changed (the admin's or player's window): MOD.Settings
    // has it at once, MOD.SettingsChanged fires at the next slot or frame.
    // False when the mod has no such setting or the value does not fit it
    // (its default's kind, its min and max).
    bool set_setting(std::string_view id, std::string_view name, const core::json5::Value& value);

    // The hot reload (docs/mods-api.md §9.3), called between ticks or
    // frames (never from a mod's code): the mod's files read again, every
    // script compiled, MOD.Save() of the running version, the new one's
    // main files run aside, then MOD.Load(saved); if that all works, the old
    // version's MOD.Unloading, its handlers, timers and commands dropped and
    // the new one runs in its place in the load order; if not, the old one
    // runs on and the result says why. The mods depending on it are
    // reloaded after it (they hold its files' values). A mod paused or not
    // loaded may be reloaded: the new version runs. Its settings keep the
    // values set where the new mod.json5 still has them. `keep_state`
    // false: MOD.Save is not asked and MOD.Load gets nil (a Save that keeps
    // failing would hold the old version for good; the console's `mod
    // reload <id> fresh`).
    ReloadResult reload(std::string_view id, bool keep_state = true);
    // The same in two steps, for single player's two sides (both switch or
    // neither): stage_reload makes the new versions of the mod and of those
    // depending on it aside, nothing switched yet; true when every one
    // loaded (`result` says which did not and why). Then commit_reload puts
    // them in place, or abort_reload drops them and the old versions run on,
    // each told `why` (the other side's failure). One reload open at a time;
    // no tick or frame between the steps.
    bool stage_reload(std::string_view id, bool keep_state, ReloadResult& result);
    void commit_reload(ReloadResult& result);
    void abort_reload(const std::string& why, ReloadResult& result);
    // The mod is among this side's.
    [[nodiscard]] bool has(std::string_view id) const noexcept;
    // Its files and its dependents' taken as they are now: the watch waits
    // for the next change (a reload that failed on another side).
    void files_seen(std::string_view id);
    // The mods whose script files (mod.json5, shared/, server/, client/,
    // components/, locale/) changed on disk since they were loaded or
    // reloaded: the game reloads them when its watch is on.
    [[nodiscard]] std::vector<std::string> changed_on_disk();

    // The state (tests, module functions): the mods' threads are its own.
    [[nodiscard]] lua_State* state() const noexcept;
    // Runs `source` as a file of mod `id` (tests, an MCP command later):
    // false and the error when it fails.
    bool run(std::string_view id, std::string_view source, std::string_view name, std::string& error);

    struct Impl;

private:
    friend class ComponentCatalog; // a host of its own, components/ only
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::mods
