// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The mods' host inside (docs/mods-api.md): what host.cpp, library.cpp,
// values.cpp and handles.cpp share.

#include <openrts/mods/host.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

#include <lua.h>
#include <lualib.h>

#include <openrts/reflect/reflect.hpp>

namespace openrts::mods {

using Clock = std::chrono::steady_clock;

struct WorldState; // world_modules.cpp: stage 2's handles, the slot's world, its events
struct NetState;   // net_storage.cpp: net's events, storage
struct ViewState;  // view_modules.cpp: stage 3's documents, forms, sounds, keys
struct AnimState;   // anim_module.cpp: the models with bones the mods animate
struct ObjectState; // object_modules.cpp: stage 4's world objects, components, classes
struct NativeModules; // native_modules.cpp: the mods' own DLLs

// Userdata tags (lua_newuserdatatagged): each kind its metatable.
enum Tag : int {
    tag_vector = 1,
    tag_location,
    tag_timer,
    tag_event,
    tag_connection,
    tag_mod_info,
    tag_native, // a native module's own object (native_modules.cpp)
    tag_handle_first = 16, // + the handle kind's index
    tag_handle_last = 96,
};

// Event sides: who may connect.
enum class EventSide : std::uint8_t { both, server, client };

// A mod's version is named by its key (Mod::key) in what it makes: its
// connections, timers, commands and the closures of its modules. A reload
// makes a new version with a new key in the same place of the load order
// (Mod::index), so the old version's things are told from the new one's.
struct Connection {
    std::uint64_t id{};
    std::size_t mod{}; // the key of the version that connected it
    int function = LUA_NOREF;
    bool once = false;
};

struct EventData {
    std::string name; // "time.Step": in errors
    EventSide side = EventSide::both;
    std::vector<Connection> connections;
};

struct EventUserdata {
    std::uint64_t event{};
    std::size_t mod{}; // the key of the mod whose table holds it: its connections are that mod's
};

struct ConnectionUserdata {
    std::uint64_t event{};
    std::uint64_t connection{};
};

struct TimerData {
    std::uint64_t id{};
    std::size_t mod{}; // its version's key
    double due{};      // game s (Snapshot::now)
    double period{};   // Every's; < 0: After's
    int function = LUA_NOREF;
};

struct TimerUserdata {
    std::uint64_t timer{};
};

struct HandleUserdata {
    int kind{};
    std::uint64_t id{};
};

struct CommandRecord {
    Command command;
    std::size_t mod{};            // its version's key
    int table = LUA_NOREF;        // the Luau Command, frozen but for the host
    std::uint64_t finished{};     // its Finished event
    std::uint64_t made_slot{};    // the slot it was made in (0: a main file)
    std::uint64_t order{};        // the order it was decided in: Finished in that order
    bool decided = false;
    Outcome outcome;
    // A "set field" through a handle.
    int handle_kind = -1;
    std::uint64_t handle_id{};
    const reflect::Member* member = nullptr;
    reflect::Value value;
    // A described method called by values through a handle (kind
    // "method.call"): the method and its arguments, in place of the field.
    const reflect::Method* method = nullptr;
    std::vector<reflect::Value> arguments;
    // Done whatever else was asked of its target this tick (a method's
    // commands in order, reflect::Policy::ordered): never replaced by a
    // later one, never a conflict.
    bool keep_all = false;
    // A train's command (stage 2): the trains it names, their versions when
    // made, the equipment its rights are on (§3.4).
    std::uint32_t train{}, second{};
    std::optional<std::uint64_t> second_version;
    std::string equipment;
    // Stage 4's object commands: what to make or change (object_modules.cpp).
    std::shared_ptr<void> payload;
};

struct Mod {
    std::size_t index{};          // its place in the load order: handlers, timers and commands go in it
    std::size_t key{};            // this version's own number (Impl::keyed)
    ModSource source;
    int category{};               // its Luau memory category
    lua_State* thread = nullptr;  // its code runs here (its memory category, threaddata)
    int thread_ref = LUA_NOREF;
    int base = LUA_NOREF;         // its environment under each file's: MOD, print, tr, trf
    int file_meta = LUA_NOREF;    // each file environment's metatable (__index = base)
    int info = LUA_NOREF;         // MOD
    int settings = LUA_NOREF;     // MOD.Settings
    int save = LUA_NOREF, load = LUA_NOREF; // MOD.Save, MOD.Load
    int own_tables = LUA_NOREF;   // handle → its table for this mod (GetTable, h.X)
    std::uint64_t settings_changed{}, unloading{}; // its events
    std::map<std::string, int> modules;   // resolved path or "@openrts/x" → ref of what it gave
    std::vector<std::string> loading;     // require's chain now (cycles)
    std::vector<std::pair<std::string, int>> chunks; // each file's loaded chunks (path lower case, ref): the debugger's breakpoints
    std::map<std::string, std::string> texts; // tr: the player's language over Russian
    ModState state = ModState::running;
    std::string why;
    bool started = false;         // its main files ran
    bool retired = false;         // an old version after a reload: its functions raise an error
    std::uint64_t stamp{};        // its script files as loaded (changed_on_disk)
    std::size_t reloads = 0;      // its versions loaded since the first
    std::string reload_note;      // the last reload: done, or why the old version runs on
    // Limits: its operations (what the game decides by) and the
    // processor's ms (the load) this tick or frame so far, and the last one's.
    std::uint64_t tick_ops = 0, last_ops = 0;
    double tick_ms = 0.0;
    double last_ms = 0.0;
    double window_ms = 0.0;
    std::size_t window_count = 0;
    Clock::time_point window_start{};
    double average_ms = 0.0;
    bool warned_average = false;
    bool throttled = false;       // client: timers and Frame every other frame
    bool over_tick = false;       // server: over the most a tick, the rest waits
    Clock::time_point over_told{};
    std::size_t commands_tick = 0, commands_last = 0;
    bool warned_commands = false;
    std::size_t timer_count = 0, connection_count = 0; // at once: held to the limits
    std::size_t assisted = 0;     // its bytes when it last helped the collector (the interrupt)
    // Its lines to the journal: a bucket refilled log_lines_per_s a second.
    double log_tokens = 200.0;
    Clock::time_point log_filled{};
    std::size_t log_skipped = 0;
    std::vector<std::string> settings_pending; // SettingsChanged's names
    // The "Scripts" window.
    std::vector<ModError> errors;
    std::size_t error_count = 0;
    std::vector<std::pair<std::string, std::string>> debug;
    std::deque<std::string> lines; // its journal's last lines

    [[nodiscard]] const std::string& id() const noexcept { return source.manifest.id; }
};

struct ModHost::Impl {
    Side side;
    Limits limits;
    ModHost* host = nullptr;
    lua_State* main = nullptr;
    bool table_vectors = false; // use_table_vectors(): the bench's
    int vector_meta = LUA_NOREF; // the table Vector's metatable
    std::function<void(LogLevel, const std::string&)> log;
    std::vector<std::unique_ptr<Mod>> mods;      // the versions running, in the load order
    std::vector<Mod*> keyed{nullptr};            // each version by its key (0: none)
    std::vector<std::unique_ptr<Mod>> retired;   // old versions: another mod may hold their functions still
    // A reload open (§9.3): the new versions made aside, not switched yet,
    // each with its slot; the slots of the whole set (the mod and those
    // depending on it). Single player's two sides switch together.
    struct Staged {
        std::size_t slot{};
        std::unique_ptr<Mod> mod;
    };
    std::vector<Staged> staged;
    std::vector<std::size_t> staging_slots;
    bool staging = false;
    // Per memory category: the other version's bytes beside it until the
    // switch (a reload counts the new version in the old one's limit).
    std::vector<std::size_t> allowance;
    [[nodiscard]] std::size_t allowance_of(int category) const noexcept {
        return category >= 0 && static_cast<std::size_t>(category) < allowance.size() ? allowance[static_cast<std::size_t>(category)] : 0;
    }

    // The world now and as the last slot or frame saw it.
    Snapshot current, previous;
    bool loaded = false;
    std::uint64_t frames = 0;

    // Running mod code: whose, until when, how deep.
    Mod* running = nullptr;
    int depth = 0;
    // The outermost call's budgets: the operations counted so far (Luau's
    // safe points passed in any mod's code) and where the call is stopped;
    // apart from them, the real time after which it has hung.
    std::uint64_t ops = 0, ops_limit = UINT64_MAX;
    Clock::time_point deadline = Clock::time_point::max();
    bool hung = false; // the call now stopped was stopped by the watchdog
    int traceback_ref = 0; // the error handler of every call, made once (no closure a call)
    int limit_category = 0; // the allocator's: the memory category held to its limit
    Mod* timed_out = nullptr; // whose code ran when the call's time ran out: paused after it

    // Events, timers, commands.
    std::uint64_t next_id = 0;
    std::uint64_t slots = 0, decisions = 0;
    std::map<std::uint64_t, EventData> events;
    std::uint64_t step_event{}, frame_event{}, pause_event{};
    std::map<std::uint64_t, TimerData> timers;
    std::vector<CommandRecord> commands;  // made, not yet fired
    // What changed this tick and who changed it (§2.5): the target → who, the value.
    std::map<std::string, std::pair<std::string, Argument>> ledger;
    // changed_by() before the slot: the ledger of the tick the slot begins.
    std::map<std::string, std::pair<std::string, Argument>> people;

    // Types, handles, modules.
    std::vector<std::pair<std::string, const reflect::TypeInfo*>> types;
    std::vector<HandleKind> kinds;
    std::vector<int> handle_cache; // per kind: id → its handle (weak values)
    // A described type's fields, methods and events by their Luau names
    // (PascalCase), made once. The fields the description keeps to the
    // engine (Meta::internal) are not among them.
    struct MethodEntry {
        const reflect::Method* method = nullptr;
        std::string name; // "HasTag"
        // Called by values: its parameters and result as fields are checked and pushed.
        std::vector<reflect::Member> parameters;
        reflect::Member result;
        // Bound by the host (ModHost::bind_method): the handle at 1, the arguments from 2.
        std::function<int(lua_State*, std::uint64_t id)> bound;
    };
    struct TypeIndex {
        std::deque<std::string> names;
        std::unordered_map<std::string_view, const reflect::Member*> by_name;
        std::unordered_map<std::string_view, MethodEntry> methods;
        std::unordered_map<std::string_view, const reflect::Event*> events;
    };
    std::unordered_map<const reflect::TypeInfo*, TypeIndex> type_index;
    [[nodiscard]] TypeIndex& index_of(const reflect::TypeInfo& type);
    [[nodiscard]] const reflect::Member* field(const reflect::TypeInfo& type, std::string_view key);
    // The described events the mods asked for (h.Changed): the thing's kind
    // and id, the event → the host's event (made when first read, dropped
    // with the thing: forget_handle).
    std::map<std::tuple<int, std::uint64_t, const reflect::Event*>, std::uint64_t> described_events;
    // That event (made when `make`); 0: nobody asked for it.
    [[nodiscard]] std::uint64_t described_event(int kind, std::uint64_t id, const reflect::Event& event, bool make);
    // Fires it when somebody listens.
    void fire_described(int kind, std::uint64_t id, const reflect::Event* event, const std::function<int(lua_State*)>& push);
    std::map<std::string, std::function<void(lua_State*)>> extra_modules;

    // Stage 6: the debugger's breakpoints (debugger.cpp).
    std::vector<ModHost::Breakpoint> breakpoints;

    // Stage 2.
    WorldData* world_data = nullptr;
    // A car's data as described (ModHost::set_car_data_types); null: not given.
    const reflect::TypeInfo* car_data_type = nullptr;
    const reflect::TypeInfo* engine_data_type = nullptr;
    std::shared_ptr<WorldState> world;
    std::shared_ptr<NetState> net;
    // Stage 3.
    View* view = nullptr;
    Forms* forms = nullptr;
    bool servers_mods = false;
    std::shared_ptr<ViewState> view_state;
    std::shared_ptr<AnimState> anim_state; // anim_module.cpp
    // Stage 4.
    std::shared_ptr<ObjectState> objects;
    // Native modules (native_modules.cpp).
    std::shared_ptr<NativeModules> native;
    bool catalog_only = false; // a ComponentCatalog's: components/ only, no main files

    Impl(Side s, Limits l) : side(s), limits(l) {}

    [[nodiscard]] std::uint64_t new_id() noexcept { return ++next_id; }
    void write(LogLevel level, const std::string& line) const;
    void note(Mod& mod, LogLevel level, const std::string& text) const;
    void report_error(Mod& mod, const std::string& message);

    // Calls the function under `arguments` on `thread` as `mod`'s code (its
    // time, its memory, the time limit); false and `error` when it failed
    // (told and counted by the caller: report_error).
    bool call(Mod& mod, lua_State* thread, int arguments, int results, std::uint64_t limit_ops, std::string& error);

    // Events.
    std::uint64_t new_event(std::string name, EventSide side);
    void push_event(lua_State* l, std::uint64_t event, std::size_t mod);
    // Calls each connection (the mods in the load order); `push` puts the
    // arguments on the mod's thread and gives their count.
    void fire(std::uint64_t event, const std::function<int(lua_State*)>& push, bool step = false);
    void drop_event(std::uint64_t event);

    // Commands.
    void push_command(lua_State* l, Mod& mod, Command command, CommandRecord extra = {});
    void decide(CommandRecord& record, Outcome outcome);
    void fire_finished();

    // Mods.
    [[nodiscard]] Mod* find(std::string_view id) const noexcept;
    [[nodiscard]] Mod* mod_of(lua_State* l) const noexcept;
    // A version by its key; its place in the load order.
    [[nodiscard]] Mod& by_key(std::size_t key) const { return *keyed.at(key); }
    [[nodiscard]] std::size_t order(std::size_t key) const { return keyed.at(key)->index; }
    // The version a module's function belongs to (its upvalue): an error
    // raised on `l` when that version was replaced by a reload.
    [[nodiscard]] Mod& live(lua_State* l, std::size_t key) const;
    void drop(Mod& mod, ModState state, std::string why);
    // Its main files run; false and `failure` (its first line) when one failed.
    bool start(Mod& mod, std::string& failure);
    // A reload's new version of the mod in place `slot` made aside (§9.3,
    // steps 1-3); null and `why` when it did not load.
    std::unique_ptr<Mod> stage_one(std::size_t slot, bool keep_state, std::string& why);
    // A mod by id for require and the dependencies' check: a staged new
    // version first (a reload's set loads against its new dependencies).
    [[nodiscard]] Mod* find_for_require(std::string_view id) const noexcept;
    // An old version let go: what it made dropped, its functions raise from now on.
    void retire(Mod& mod);
    // A file of `owner` (resolved path) run once; its value pushed on `caller`.
    void require_file(lua_State* caller, Mod& owner, const std::string& path);
    void push_module(lua_State* caller, Mod& mod, const std::string& name);
    void run_timers(bool frame);
    void account(Mod& mod, bool frame);
};

// The host from a Luau state (lua_callbacks()->userdata).
[[nodiscard]] ModHost::Impl& impl_of(lua_State* l);

// library.cpp: the engine modules, made per mod.
void push_util(lua_State* l, ModHost::Impl& impl, Mod& mod);
void push_time(lua_State* l, ModHost::Impl& impl, Mod& mod);
void push_world(lua_State* l, ModHost::Impl& impl, Mod& mod);
void push_components(lua_State* l, ModHost::Impl& impl, Mod& mod);
// What the world module has of stage 2 (world_modules.cpp): Route, Weather,
// Season, WeatherChanged, SetWeather, SetSeason, GroundHeight, Raycast,
// ToLatLon; on the table at the top.
void add_world_members(lua_State* l, ModHost::Impl& impl, Mod& mod);
// A finished module table frozen; `stages` names later stages' members.
void freeze_module(lua_State* l, const char* module, std::initializer_list<std::pair<const char*, int>> stages = {});
void set_function(lua_State* l, const char* name, lua_CFunction function, const Mod* mod = nullptr);
// A module's function's mod (its first upvalue), raising once it was reloaded.
[[nodiscard]] Mod& upvalue_mod(lua_State* l);
// A command's maker: the server's side, the mod's permission; else an error.
Mod& command_maker(lua_State* l, const char* what, Permission permission);

// world_modules.cpp: stage 2's handle kinds (at the host's making), its
// modules, the slot's world and its events.
void open_world(ModHost::Impl& impl);
void push_trains(lua_State* l, ModHost::Impl& impl, Mod& mod);
void push_track(lua_State* l, ModHost::Impl& impl, Mod& mod);
void push_players(lua_State* l, ModHost::Impl& impl, Mod& mod);
// The slot's or frame's start: the world read again when asked, the events
// of the last tick found by comparing it with the last one seen.
void world_slot(ModHost::Impl& impl);
// The world as it is when mods load: the events not yet watched start
// from it (no events fired; those already watched wait for the slot).
void world_baseline(ModHost::Impl& impl);
// A command applied: its rights checked against the world now (§2.4, §3.4).
[[nodiscard]] std::optional<Outcome> check_rights(ModHost::Impl& impl, const CommandRecord& record);

// net_storage.cpp.
void open_net(ModHost::Impl& impl);
void push_net(lua_State* l, ModHost::Impl& impl, Mod& mod);
void push_storage(lua_State* l, ModHost::Impl& impl, Mod& mod);
// The players' events of the slot (server) or the server's (client frame).
void net_slot(ModHost::Impl& impl);
// A mod let go (unload, retire): its storage written, its events dropped.
void net_mod_gone(ModHost::Impl& impl, Mod& mod);
void storage_write_all(ModHost::Impl& impl, bool everything);

// view_modules.cpp: stage 3 (§6.10 - §6.13).
void open_view(ModHost::Impl& impl);
void push_ui(lua_State* l, ModHost::Impl& impl, Mod& mod);
void push_sound(lua_State* l, ModHost::Impl& impl, Mod& mod);
void push_input(lua_State* l, ModHost::Impl& impl, Mod& mod);
void push_render(lua_State* l, ModHost::Impl& impl, Mod& mod);
// The client's frame: the players' clicks and closings, the keys pressed.
void view_frame(ModHost::Impl& impl);
// The server's slot: the forms' replies; its outputs: their models' changes.
void view_slot(ModHost::Impl& impl);
void view_end_tick(ModHost::Impl& impl);
// A mod dropped (failed, reloaded, unloaded): its documents, forms, sounds and keys closed.
void view_mod_gone(ModHost::Impl& impl, Mod& mod);
// view_modules.cpp: a file a mod's side names: "/x" from the mod's root, else
// in the side's folder, then in shared/; nullopt: it is not there.
[[nodiscard]] std::optional<std::string> file_of_side(const Mod& mod, std::string_view path, const char* side);
// anim_module.cpp (§1.21): the models with bones at a player.
void open_anim(ModHost::Impl& impl);
void push_anim(lua_State* l, ModHost::Impl& impl, Mod& mod);
// The client's frame: what the game said of them, their events; those gone.
void anim_frame(ModHost::Impl& impl);
void anim_mod_gone(ModHost::Impl& impl, Mod& mod);
// The objects' (ModHost::drawn_objects), by the object.
[[nodiscard]] std::map<std::uint64_t, std::shared_ptr<const DrawnAnimation>> object_animations(const ModHost::Impl& impl);
// object_modules.cpp: stage 4 (§6.3, §6.4).
void open_objects(ModHost::Impl& impl);
// world's object functions (Find ... Create) on the table at the top.
void add_object_members(lua_State* l, ModHost::Impl& impl, Mod& mod);
// component(name): the global of a mod's files (upvalue 1: its key).
int component_global(lua_State* l);
// The class of components/<name>.luau pushed on `l` (made when new); false
// and `error` when the name cannot be a class's.
bool push_component_class(lua_State* l, ModHost::Impl& impl, Mod& mod, const std::string& name, std::string& error);
// A mod's classes described (after its main files): false and `error` when one's Fields are wrong.
bool finish_classes(ModHost::Impl& impl, Mod& mod, std::string& error);
// The slot's or frame's start: what the server sent (client), the new
// components' Start, the queued FieldChanged and Changed, the objects being destroyed.
void objects_events(ModHost::Impl& impl);
// The components' Tick: on the server after time.Step, at a player after time.Frame.
void objects_tick(ModHost::Impl& impl, double dt);
// An object command applied (phase 1): nullopt when the command is none of them.
[[nodiscard]] std::optional<Outcome> objects_apply(ModHost::Impl& impl, CommandRecord& record);
// The server's outputs: each player's share of the networked objects.
void objects_end_tick(ModHost::Impl& impl, double real_dt);
// A world object's place now, for a handle of one (sound.At); nullopt for another handle or a deleted object.
std::optional<Point> object_position(ModHost::Impl& impl, const HandleUserdata& handle);
// Stage 6 (render.Light, input.ObjectUnderCursor). The object a handle
// stands for: an object's, a component's (its object's); a car's component
// gives its car in `car` and nullopt; nullopt too for another handle or a
// deleted object.
[[nodiscard]] std::optional<std::uint64_t> object_of_handle(ModHost::Impl& impl, const HandleUserdata& handle, std::uint64_t* car = nullptr);
struct ObjectPose {
    Point position;
    std::array<double, 4> rotation{0, 0, 0, 1}; // a quaternion x, y, z, w, the scene's
};
// A world object's place and turn now; nullopt when it is gone.
[[nodiscard]] std::optional<ObjectPose> object_pose(ModHost::Impl& impl, std::uint64_t object);
// The objects the player sees drawn (a Model, visible): their places.
[[nodiscard]] std::vector<std::pair<std::uint64_t, Point>> drawn_object_places(ModHost::Impl& impl);
// A world object's handle pushed (or nil when it is gone).
void push_world_object(lua_State* l, ModHost::Impl& impl, std::uint64_t object);
// A mod dropped: its client view objects go.
void objects_mod_gone(ModHost::Impl& impl, Mod& mod);
// native_modules.cpp: a mod's own DLLs ("Native modules").
void open_native(ModHost::Impl& impl);
// A mod's version starts: the modules its mod.json5 names, checked (the
// file, its hash, the rules): the list ModHost::native_modules gives.
void native_declared(ModHost::Impl& impl, const Mod& mod);
// require("@native/<name>") of `mod`: the module's value pushed on `l`,
// or an error raised there with the reason.
void native_require(lua_State* l, ModHost::Impl& impl, Mod& mod, const std::string& name);
// A mod dropped: its modules closed and unloaded.
void native_mod_gone(ModHost::Impl& impl, Mod& mod);
// The host goes: all of them, before Luau's state is closed.
void native_close_all(ModHost::Impl& impl);
// A reload's switch: the old version's components to the new one's classes
// (Save of the old, Load or Start of the new), before the old is retired.
void objects_mod_switched(ModHost::Impl& impl, Mod& old, Mod& fresh);
// A field set for a car alone, as its "CarDataSet" component has it (the
// server's own, or what the server sent a player): nothing when not set.
[[nodiscard]] std::optional<core::json5::Value> car_data_set(ModHost::Impl& impl, std::uint64_t car, std::string_view path);
// What every component's handle has by its description (Set, Emit,
// FieldChanged): components.Describe adds it to a component type's own
// (the scene's types, the mods' classes; null for another described type).
[[nodiscard]] const reflect::TypeInfo* component_description(const ModHost::Impl& impl, const reflect::TypeInfo& type, bool mod_class);
// A class's Label and its methods for components.Describe (false: not a mod's class).
bool class_description(const ModHost::Impl& impl, const reflect::TypeInfo& type, std::string& label, std::vector<std::string>& methods);
// debugger.cpp (stage 6): a mod's chunk just loaded (the function on top
// of `l`): kept, the breakpoints of its file set in it; a mod's chunks let
// go; Luau's debugbreak callback.
void chunk_loaded(ModHost::Impl& impl, Mod& mod, lua_State* l, std::string_view file);
void chunks_gone(ModHost::Impl& impl, Mod& mod);
void debug_break(lua_State* l, lua_Debug* ar);
// Visual:Node (view_modules.cpp): the method of an object's Visual (owner
// 0) or a car's (owner 1); a car's Visual handle; the objects' posed nodes.
int visual_call(lua_State* l, ModHost::Impl& impl, int owner, std::uint64_t id, std::string_view name);
void push_car_visual(lua_State* l, ModHost::Impl& impl, std::uint64_t car);
[[nodiscard]] std::map<std::uint64_t, std::vector<DrawnNode>> object_nodes(const ModHost::Impl& impl);
// render.MaterialParam's colours of the objects: tint, emission by id.
[[nodiscard]] std::map<std::uint64_t, std::pair<std::array<float, 3>, std::array<float, 3>>> object_materials(const ModHost::Impl& impl);
// world_modules.cpp: the car's and the player's handle kinds.
[[nodiscard]] int car_kind(ModHost::Impl& impl);
[[nodiscard]] int player_kind(ModHost::Impl& impl);
// world_modules.cpp: the slot's trains (read once a slot or frame), whether
// they were read yet, a car of them (and its train); null: not on the track.
[[nodiscard]] const std::vector<TrainData>& slot_trains(ModHost::Impl& impl);
[[nodiscard]] bool slot_trains_read(const ModHost::Impl& impl);
[[nodiscard]] const CarData* slot_car(ModHost::Impl& impl, std::uint64_t id, const TrainData** train = nullptr);
// world_modules.cpp (stage 6): a car's centre and the way its front faces
// (unit, level), from its neighbours in its train or the train's ends;
// nullopt when it is not on the track.
[[nodiscard]] std::optional<std::pair<Point, Point>> car_frame(ModHost::Impl& impl, std::uint64_t car);
// object_modules.cpp: a car's mods' components (stage 5, §6.4): car:Get,
// Has, Components, AddComponent, RemoveComponent, ComponentLevel; its
// results' count, -1 when it has none so named.
int car_components_call(lua_State* l, ModHost::Impl& impl, std::uint64_t car, std::string_view name);
// object_modules.cpp: a mod's components.Emitted (made when first asked).
[[nodiscard]] std::uint64_t emitted_event(ModHost::Impl& impl, Mod& mod);
// object_modules.cpp: a mod's components on cars and their Ticks skipped, for its status.
void car_components_status(const ModHost::Impl& impl, const Mod& mod, ModStatus& status);
// library.cpp: Event:Connect with the event at 1 and the function at 2.
int connect_event(lua_State* l, bool once);
// Writes the value at `index` of `l` as JSON5 and reads it back: what a document's model takes.
[[nodiscard]] core::json5::Value value_json5(lua_State* l, int index);
// The metatables of events, connections and timers.
void open_library(lua_State* l);

// values.cpp: Vector, Location, JSON5.
void open_values(lua_State* l);
void push_vector(lua_State* l, double x, double y, double z);
[[nodiscard]] bool to_vector(lua_State* l, int index, double out[3]); // false: not a Vector
void push_location(lua_State* l, int tile_x, int tile_z, double x, double y, double z);
[[nodiscard]] bool to_location(lua_State* l, int index, double out[5]); // tile x, tile z, x, y, z
// util.Json5: a value as text (strict JSON or JSON5, indented or one line).
[[nodiscard]] std::string encode_json5(lua_State* l, int index, bool strict, bool indent);
void push_json5(lua_State* l, const core::json5::Value& value);
[[nodiscard]] std::int16_t atom_of(const char* text, std::size_t length) noexcept;
// Atoms (useratom) the C functions switch on.
enum Atom : std::int16_t {
    atom_none = -1,
    atom_x, atom_y, atom_z, atom_length, atom_distance, atom_distance_xyz, atom_unpack, atom_offset, atom_add, atom_to_local,
    atom_tile_x, atom_tile_z,
    atom_connect, atom_once, atom_disconnect, atom_connected, atom_cancel, atom_active, atom_get_table, atom_id,
};

// handles.cpp.
void open_handles(lua_State* l, ModHost::Impl& impl, int kind);
[[nodiscard]] HandleUserdata* to_handle(lua_State* l, int index);
void forget_handle(ModHost::Impl& impl, int kind, std::uint64_t id);
// A Luau value as a field takes it, checked: an error raised on `l` when it does not fit.
[[nodiscard]] reflect::Value field_value(lua_State* l, int index, const reflect::Member& member, const std::string& owner);
// A field's value as Luau has it.
void push_value(lua_State* l, const reflect::Member& member, const reflect::Value& value, const std::string& owner);
// A described method's command applied on the thing (`record.method`, its
// arguments): the outcome, the kind told (HandleKind::called) when done.
[[nodiscard]] Outcome call_method(const HandleKind& kind, void* object, const CommandRecord& record);

} // namespace openrts::mods
