// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A train plugin in Luau (docs/mods-api.md §7): a locomotive's logic in the
// style of the DLLs' ts.h, behind the native plugins' table
// (native_plugin.cpp calls it as it calls a DLL). One VM a plugin, its own
// limits (§1.6): its memory, each call's time, its steps' average time.

#include <openrts/trainplugin/script_plugin.hpp>

#include "script_plugin_internal.hpp"

#include <openrts/core/json5.hpp>
#include <openrts/core/thread_time.hpp>
#include <openrts/script/luau.hpp>
#include <openrts/trainplugin/native_plugin.hpp>
#include <openrts/ui/text.hpp>

#include <lua.h>
#include <lualib.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <unordered_map>

namespace openrts::trainplugin {

namespace json5 = core::json5;

namespace {

using Clock = std::chrono::steady_clock;

std::mutex& limits_mutex() {
    static std::mutex m;
    return m;
}

ScriptLimits& limits_store() {
    static ScriptLimits l;
    return l;
}

std::function<void(const std::string&)>& log_sink() {
    static std::function<void(const std::string&)> sink;
    return sink;
}

// A line to the journal (the game's stderr, or the tests' sink).
void journal(const std::string& line) {
    std::function<void(const std::string&)> sink;
    {
        std::lock_guard lock(limits_mutex());
        sink = log_sink();
    }
    if (sink) sink(line);
    else std::fprintf(stderr, "%s\n", line.c_str());
}

struct StatusBox {
    std::mutex mutex;
    ScriptPluginStatus status;
};

std::mutex& registry_mutex() {
    static std::mutex m;
    return m;
}

std::vector<std::weak_ptr<StatusBox>>& registry() {
    static std::vector<std::weak_ptr<StatusBox>> r;
    return r;
}

enum Tag : int { tag_engine = 1, tag_loco = 2, tag_display = 3 };

constexpr int wire_count = 64;
constexpr std::size_t debug_most = 64;       // Debug's names
constexpr std::size_t debug_text_most = 200; // a Debug value's characters
constexpr std::size_t lines_kept = 64;
constexpr int sub_steps_most = 16;
constexpr std::size_t save_most = 64u << 10; // OnSave's data, as JSON5
constexpr int save_depth_most = 32;
constexpr const char* stack_mark = "\nstack:\n";
// Their fields change from step to step: read every time (Luau would read
// `Loco.Speed` once, when the file loads, as it does `math.max`).
constexpr const char* live_globals[] = {"Loco", "Engine", nullptr};

std::string lower(std::string_view s) {
    std::string r(s);
    for (auto& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

std::string first_line(const std::string& text) {
    return text.substr(0, text.find('\n'));
}

std::string cut(std::string text, const std::size_t most) {
    if (text.size() > most) {
        text.resize(most);
        // Not inside a UTF-8 character.
        while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) text.pop_back();
        if (!text.empty() && (static_cast<unsigned char>(text.back()) & 0x80)) text.pop_back();
        text += "…";
    }
    return text;
}

} // namespace

void set_script_limits(const ScriptLimits& limits) {
    std::lock_guard lock(limits_mutex());
    limits_store() = limits;
}

ScriptLimits script_limits() {
    std::lock_guard lock(limits_mutex());
    return limits_store();
}

void set_script_log(std::function<void(const std::string&)> sink) {
    std::lock_guard lock(limits_mutex());
    log_sink() = std::move(sink);
}

std::vector<ScriptPluginStatus> script_plugins() {
    std::vector<ScriptPluginStatus> out;
    std::lock_guard lock(registry_mutex());
    auto& r = registry();
    std::erase_if(r, [](const std::weak_ptr<StatusBox>& w) { return w.expired(); });
    for (const auto& w : r) {
        if (const auto box = w.lock()) {
            std::lock_guard inner(box->mutex);
            out.push_back(box->status);
        }
    }
    return out;
}

struct ScriptPlugin;

// One Luau state of a plugin (a reload makes a new one beside it until the
// new file has started).
struct ScriptVm {
    ScriptPlugin* plugin = nullptr;
    lua_State* main = nullptr;
    lua_State* thread = nullptr;
    int thread_ref = LUA_NOREF;
    int displays_ref = LUA_NOREF;
    std::size_t used = 0, assisted = 0, limit = 0;
    // A call's budgets: its operations (Luau's safe points passed, counted
    // here) and, apart from them, the real time after which it has hung.
    std::uint64_t ops = 0, ops_limit = UINT64_MAX;
    Clock::time_point deadline = Clock::time_point::max();
    std::map<std::string, int> modules; // require()d files' values by path key (LUA_NOREF: loading)
    std::vector<std::pair<core::VirtualPath, std::string>> files; // what it read: the reload's check

    ScriptVm() = default;
    ScriptVm(const ScriptVm&) = delete;
    ScriptVm& operator=(const ScriptVm&) = delete;
    ~ScriptVm() {
        if (main) lua_close(main);
    }
};

struct ScriptPlugin {
    NativeLocomotive* loco = nullptr;
    std::shared_ptr<const core::Vfs> vfs;
    core::VirtualPath file;
    ScriptLimits limits;
    std::unique_ptr<ScriptVm> vm;
    bool failed = false;
    std::string error, reload_error;
    // Engine: what it gives the physics, kept from step to step.
    DtreTrainOutputs engine{};
    DtreTrainInputs inputs{};
    double acceleration = 0.0;
    float last_speed = 0.0f;
    bool have_speed = false;
    std::array<double, wire_count> wires_now{}, wires_next{};
    std::unordered_map<std::string, DtreHandle> control_names, indicator_names;
    // Its budgets (§1.6): the steps' average of operations (what skips a
    // step) and of the processor's ms (the load guard).
    double average_ops = 0.0;
    double average_ms = 0.0;
    bool warned_cpu = false;
    bool skipping = false;
    std::uint64_t steps = 0, skipped = 0, reloads = 0;
    std::size_t sounds_this_step = 0;
    double message_tokens = 10.0, line_tokens = 200.0;
    Clock::time_point tokens_at = Clock::now();
    std::size_t lines_dropped = 0;
    std::vector<std::pair<std::string, std::string>> values;
    std::deque<std::string> lines;
    std::uint64_t generation = 0;
    Clock::time_point next_check = Clock::now() + std::chrono::seconds(1);
    Clock::time_point next_status{};
    std::shared_ptr<StatusBox> status = std::make_shared<StatusBox>();

    std::unique_ptr<ScriptVm> make_vm(std::string& why);
    bool run_file(ScriptVm& v, std::string& why);
    bool call(ScriptVm& v, int args, int results, std::uint64_t limit_ops, std::string& why);
    bool push_function(const char* name);
    void fail(const std::string& why);
    void step(double dt, const DtreTrainInputs* in, DtreTrainOutputs* out);
    bool request(DtreHandle control, float from, float to);
    void changed(DtreHandle control, float previous);
    void refill_tokens();
    void add_line(std::string text);
    void check_files();
    std::string save_text();
    void load_text(std::string_view text);
    void publish(bool now);
    std::string control_name(DtreHandle h) const;
    // The locomotive's own lists (NativeLocomotive's friend is this struct).
    void post_sound(std::uint32_t trigger, bool cab) { (cab ? loco->sounds_cab_ : loco->sounds_ext_).push_back(trigger); }
    void post_message(std::string text) { loco->messages_.push_back(std::move(text)); }
};

namespace {

ScriptVm& vm_of(lua_State* l) {
    return *static_cast<ScriptVm*>(lua_callbacks(l)->userdata);
}

ScriptPlugin& plugin_of(lua_State* l) {
    return *vm_of(l).plugin;
}

[[noreturn]] void raise(lua_State* l, const std::string& message) {
    luaL_error(l, "%s", message.c_str());
}

// Its memory held to the limit (frees always pass).
void* allocate(void* data, void* block, const std::size_t old_size, const std::size_t new_size) {
    auto* v = static_cast<ScriptVm*>(data);
    if (new_size == 0) {
        std::free(block);
        v->used -= std::min(v->used, old_size);
        return nullptr;
    }
    if (new_size > old_size && v->used + (new_size - old_size) > v->limit) return nullptr;
    void* moved = std::realloc(block, new_size);
    if (!moved) return nullptr;
    v->used = v->used - std::min(v->used, old_size) + new_size;
    return moved;
}

// Luau calls this at every call, return and loop round of the script: an
// operation each. A call past its operations stops with an error (the
// limit stays out: a pcall inside the script cannot keep it running): the
// same on any computer. Apart from it the watchdog: a call that has run
// for longer than a hang's real time (a clock read costs more than such a
// round, so every 64th time only; once out, every time: else the 64th
// could always fall inside a loop a pcall catches). Over half its memory
// the plugin helps the collector along, as a mod does (§1.6).
void interrupt(lua_State* l, const int gc) {
    if (gc >= 0) return;
    auto& v = vm_of(l);
    const std::uint64_t ops = ++v.ops;
    if (ops > v.ops_limit) {
        v.ops_limit = 0; // out: until the call ends
        luaL_error(l, "%s", ui::tr("the script ran past its operations limit"));
    }
    const bool hung = v.deadline == Clock::time_point::min();
    if (!hung && (ops & 63u) != 0) return;
    if (hung || (v.deadline != Clock::time_point::max() && Clock::now() > v.deadline)) {
        v.deadline = Clock::time_point::min(); // out: until the call ends
        luaL_error(l, "%s", ui::tr("the script hung: it ran past its real time limit"));
    }
    if (v.used < v.assisted) v.assisted = v.used;
    if (v.used <= v.limit / 2 || v.used - v.assisted < (64u << 10)) return;
    const auto work_kb = std::min<std::size_t>(((v.used - v.assisted) * 16) >> 10, std::size_t{1} << 20);
    lua_gc(l, LUA_GCSTEP, static_cast<int>(work_kb));
    v.assisted = v.used;
}

int traceback(lua_State* l) {
    std::size_t length = 0;
    const char* message = lua_isstring(l, 1) ? lua_tolstring(l, 1, &length) : luaL_tolstring(l, 1, &length);
    std::string text(message, length);
    if (text.find(stack_mark) == std::string::npos) {
        if (const char* trace = lua_debugtrace(l); trace && *trace) {
            text += stack_mark;
            text += trace;
            while (!text.empty() && text.back() == '\n') text.pop_back();
        }
    }
    lua_pushlstring(l, text.data(), text.size());
    return 1;
}

void set_function(lua_State* l, const char* name, lua_CFunction f) {
    lua_pushcfunction(l, f, name);
    lua_setfield(l, -2, name);
}

// "Cab:Switch(name)": the table first.
void check_self(lua_State* l, const char* table, const char* method) {
    if (lua_type(l, 1) != LUA_TTABLE) raise(l, ui::trf("call it as %s:%s(...), with a colon", table, method));
}

double check_finite(lua_State* l, const int index) {
    const double v = luaL_checknumber(l, index);
    if (!std::isfinite(v)) luaL_argerror(l, index, ui::tr("a finite number expected"));
    return v;
}

// --- Cab ----------------------------------------------------------------------

std::string names_of(const std::vector<std::string>& names) {
    std::string out;
    std::size_t shown = 0;
    for (const auto& n : names) {
        if (n.empty()) continue;
        if (shown == 40) {
            out += ", …";
            break;
        }
        if (!out.empty()) out += ", ";
        out += n;
        ++shown;
    }
    return out.empty() ? std::string(ui::tr("none")) : out;
}

DtreHandle find_handle(lua_State* l, const bool control, const int index) {
    auto& p = plugin_of(l);
    std::size_t length = 0;
    const char* name = luaL_checklstring(l, index, &length);
    std::string key(name, length);
    auto& cache = control ? p.control_names : p.indicator_names;
    if (const auto it = cache.find(key); it != cache.end()) return it->second;
    auto& cab = p.loco->cab();
    const DtreHandle h = control ? cab.find_control(key) : cab.find_indicator(key);
    if (h < 0) {
        std::vector<std::string> names;
        if (control)
            for (const auto& c : cab.controls()) names.push_back(c.name);
        else
            for (const auto& d : cab.indicators()) names.push_back(d.name);
        raise(l, control ? ui::trf("the cab has no control \"%s\"; its controls: %s", key.c_str(), names_of(names).c_str())
                         : ui::trf("the cab has no display \"%s\"; its displays: %s", key.c_str(), names_of(names).c_str()));
    }
    cache.emplace(std::move(key), h);
    return h;
}

int cab_switch(lua_State* l) {
    check_self(l, "Cab", "Switch");
    const auto h = find_handle(l, true, 2);
    lua_pushnumber(l, plugin_of(l).loco->cab().controls()[static_cast<std::size_t>(h)].state);
    return 1;
}

int cab_set_switch(lua_State* l) {
    check_self(l, "Cab", "SetSwitch");
    const auto h = find_handle(l, true, 2);
    const auto state = static_cast<float>(check_finite(l, 3));
    auto& c = plugin_of(l).loco->cab().controls()[static_cast<std::size_t>(h)];
    c.state = c.target = c.frame = state; // the plugin's own move: no request, no OnSwitched
    return 0;
}

int cab_display(lua_State* l) {
    check_self(l, "Cab", "Display");
    const auto h = find_handle(l, false, 2);
    auto& v = vm_of(l);
    lua_getref(l, v.displays_ref);
    lua_rawgeti(l, -1, h + 1);
    if (!lua_isnil(l, -1)) return 1;
    lua_pop(l, 1);
    *static_cast<DtreHandle*>(lua_newuserdatataggedwithmetatable(l, sizeof(DtreHandle), tag_display)) = h;
    lua_pushvalue(l, -1);
    lua_rawseti(l, -3, h + 1);
    return 1;
}

CabModel::Indicator& display_of(lua_State* l) {
    auto* h = static_cast<DtreHandle*>(lua_touserdatatagged(l, 1, tag_display));
    if (!h) raise(l, ui::tr("a cab display expected"));
    return plugin_of(l).loco->cab().indicators()[static_cast<std::size_t>(*h)];
}

int display_index(lua_State* l) {
    auto& d = display_of(l);
    const std::string_view key = luaL_checkstring(l, 2);
    if (key == "Value") lua_pushnumber(l, d.value);
    else if (key == "State") lua_pushinteger(l, static_cast<int>(d.state));
    else if (key == "Name") lua_pushlstring(l, d.name.data(), d.name.size());
    else raise(l, ui::trf("a cab display has no field %s (its fields: Value, State, Name)", std::string(key).c_str()));
    return 1;
}

int display_newindex(lua_State* l) {
    auto& d = display_of(l);
    const std::string_view key = luaL_checkstring(l, 2);
    if (key == "Value") {
        d.value = static_cast<float>(check_finite(l, 3));
    } else if (key == "State") {
        const double s = check_finite(l, 3);
        if (s < 0.0 || s > 65535.0) luaL_argerror(l, 3, ui::tr("a state from 0 to 65535 expected"));
        d.state = static_cast<std::uint32_t>(s);
    } else {
        raise(l, ui::trf("a cab display's %s cannot be written (Value and State can)", std::string(key).c_str()));
    }
    return 0;
}

// --- Engine -------------------------------------------------------------------

enum class Out : std::uint8_t { force, brake_force, pipe_rate, reservoir_rate, independent, equalising, ep, sanding, pantographs, main_switch, systems, emergency };

struct OutField {
    const char* name;
    Out field;
};

constexpr OutField engine_fields[] = {
    {"Force", Out::force},           {"BrakeForce", Out::brake_force}, {"TrainPipeRate", Out::pipe_rate},
    {"MainReservoirRate", Out::reservoir_rate}, {"IndependentBrake", Out::independent}, {"Equalising", Out::equalising},
    {"EpValue", Out::ep},            {"Sanding", Out::sanding},        {"Pantographs", Out::pantographs},
    {"MainSwitch", Out::main_switch}, {"BrakeSystems", Out::systems},   {"Emergency", Out::emergency},
};

std::string engine_field_names() {
    std::string out;
    for (const auto& f : engine_fields) out += (out.empty() ? "" : ", ") + std::string(f.name);
    return out;
}

const OutField* engine_field(lua_State* l) {
    const std::string_view key = luaL_checkstring(l, 2);
    for (const auto& f : engine_fields)
        if (key == f.name) return &f;
    raise(l, ui::trf("Engine has no field %s (its fields: %s)", std::string(key).c_str(), engine_field_names().c_str()));
}

int engine_index(lua_State* l) {
    const auto& e = plugin_of(l).engine;
    switch (engine_field(l)->field) {
    case Out::force: lua_pushnumber(l, e.traction_force); break;
    case Out::brake_force: lua_pushnumber(l, e.brake_force); break;
    case Out::pipe_rate: lua_pushnumber(l, e.brake_pipe_rate); break;
    case Out::reservoir_rate: lua_pushnumber(l, e.main_reservoir_rate); break;
    case Out::independent: lua_pushnumber(l, e.independent_brake); break;
    case Out::equalising: lua_pushnumber(l, e.equalising); break;
    case Out::ep: lua_pushnumber(l, e.ep_value); break;
    case Out::sanding: lua_pushboolean(l, e.sanding > 0.5f); break;
    case Out::pantographs: lua_pushinteger(l, static_cast<int>(e.pantographs)); break;
    case Out::main_switch: lua_pushboolean(l, e.main_switch != 0); break;
    case Out::systems: lua_pushinteger(l, static_cast<int>(e.brake_systems)); break;
    case Out::emergency: lua_pushboolean(l, e.emergency != 0); break;
    }
    return 1;
}

bool check_flag(lua_State* l) {
    if (lua_isboolean(l, 3)) return lua_toboolean(l, 3) != 0;
    return check_finite(l, 3) != 0.0;
}

std::uint32_t check_bits(lua_State* l) {
    const double v = check_finite(l, 3);
    if (v < 0.0 || v > 4294967295.0) luaL_argerror(l, 3, ui::tr("a whole number from 0 expected"));
    return static_cast<std::uint32_t>(v);
}

int engine_newindex(lua_State* l) {
    auto& e = plugin_of(l).engine;
    switch (engine_field(l)->field) {
    case Out::force: e.traction_force = static_cast<float>(check_finite(l, 3)); break;
    case Out::brake_force: e.brake_force = static_cast<float>(check_finite(l, 3)); break;
    case Out::pipe_rate: e.brake_pipe_rate = static_cast<float>(check_finite(l, 3)); break;
    case Out::reservoir_rate: e.main_reservoir_rate = static_cast<float>(check_finite(l, 3)); break;
    case Out::independent: e.independent_brake = static_cast<float>(check_finite(l, 3)); break;
    case Out::equalising: e.equalising = static_cast<float>(check_finite(l, 3)); break;
    case Out::ep: e.ep_value = static_cast<float>(check_finite(l, 3)); break;
    case Out::sanding: e.sanding = check_flag(l) ? 1.0f : 0.0f; break;
    case Out::pantographs: e.pantographs = check_bits(l); break;
    case Out::main_switch: e.main_switch = check_flag(l) ? 1u : 0u; break;
    case Out::systems: e.brake_systems = check_bits(l); break;
    case Out::emergency: e.emergency = check_flag(l) ? 1u : 0u; break;
    }
    return 0;
}

// --- Loco ---------------------------------------------------------------------

constexpr const char* loco_names =
    "Time, Speed, Acceleration, BrakePipe, BrakeCylinder, MainReservoir, Independent, LineVoltage, LineFrequency, Player, Flipped, "
    "Master, Name, Kind, Engines, Axles, Mass";

int loco_index(lua_State* l) {
    auto& p = plugin_of(l);
    const auto& in = p.inputs;
    const auto* definition = p.loco->definition();
    const auto* engine = definition && definition->engine ? &*definition->engine : nullptr;
    const std::string_view key = luaL_checkstring(l, 2);
    if (key == "Time") lua_pushnumber(l, in.time);
    else if (key == "Speed") lua_pushnumber(l, in.speed);
    else if (key == "Acceleration") lua_pushnumber(l, p.acceleration);
    else if (key == "BrakePipe") lua_pushnumber(l, in.brake_pipe);
    else if (key == "BrakeCylinder") lua_pushnumber(l, in.brake_cylinder);
    else if (key == "MainReservoir") lua_pushnumber(l, in.main_reservoir);
    else if (key == "Independent") lua_pushnumber(l, in.independent);
    else if (key == "LineVoltage") lua_pushnumber(l, in.line_voltage);
    else if (key == "LineFrequency") lua_pushnumber(l, in.line_frequency);
    else if (key == "Player") lua_pushboolean(l, (in.flags & DTRE_INPUT_PLAYER) != 0);
    else if (key == "Flipped") lua_pushboolean(l, (in.flags & DTRE_INPUT_FLIPPED) != 0);
    else if (key == "Master") lua_pushboolean(l, (in.flags & DTRE_INPUT_MASTER) != 0);
    else if (key == "Name") {
        const std::string name = definition ? definition->name : std::string();
        lua_pushlstring(l, name.data(), name.size());
    } else if (key == "Kind") {
        const char* kind = !engine                                        ? "unknown"
                           : engine->kind == formats::EngineKind::electric ? "electric"
                           : engine->kind == formats::EngineKind::diesel   ? "diesel"
                           : engine->kind == formats::EngineKind::steam    ? "steam"
                                                                           : "unknown";
        lua_pushstring(l, kind);
    } else if (key == "Engines") lua_pushinteger(l, engine ? static_cast<int>(engine->num_engines) : 0);
    else if (key == "Axles") lua_pushinteger(l, engine ? static_cast<int>(engine->num_axles) : 0);
    else if (key == "Mass") lua_pushnumber(l, definition ? definition->mass : 0.0);
    else raise(l, ui::trf("Loco has no field %s (its fields: %s)", std::string(key).c_str(), loco_names));
    return 1;
}

int loco_newindex(lua_State* l) {
    raise(l, ui::trf("Loco.%s cannot be written: the locomotive's readings are read only (what it gives goes in Engine)", luaL_checkstring(l, 2)));
}

// --- Sound, messages, parameters, Debug, print ---------------------------------

int sound_post(lua_State* l) {
    check_self(l, "Sound", "Post");
    auto& p = plugin_of(l);
    const double trigger = check_finite(l, 2);
    if (trigger < 0.0 || trigger > 4294967295.0 || trigger != std::floor(trigger)) luaL_argerror(l, 2, ui::tr("a trigger's number expected"));
    const bool cab = lua_toboolean(l, 3) != 0;
    if (p.sounds_this_step >= p.limits.sounds_a_step) return 0;
    ++p.sounds_this_step;
    p.post_sound(static_cast<std::uint32_t>(trigger), cab);
    return 0;
}

int show_message(lua_State* l) {
    auto& p = plugin_of(l);
    std::size_t length = 0;
    const char* text = luaL_checklstring(l, 1, &length);
    p.refill_tokens();
    if (p.message_tokens < 1.0) return 0;
    p.message_tokens -= 1.0;
    p.post_message(cut(std::string(text, length), 400));
    return 0;
}

int param(lua_State* l) {
    auto& p = plugin_of(l);
    const std::string wanted = lower(luaL_checkstring(l, 1));
    const double fallback = luaL_optnumber(l, 2, 0.0);
    const auto* definition = p.loco->definition();
    if (definition && definition->engine) {
        for (const auto& e : definition->engine->parameters) {
            if (e.name == wanted) {
                lua_pushnumber(l, e.value);
                return 1;
            }
        }
    }
    lua_pushnumber(l, fallback);
    return 1;
}

int debug_value(lua_State* l) {
    auto& p = plugin_of(l);
    const std::string name = cut(luaL_checkstring(l, 1), 64);
    std::size_t length = 0;
    const char* text = luaL_tolstring(l, 2, &length);
    std::string value = cut(std::string(text, length), debug_text_most);
    for (auto& [n, v] : p.values) {
        if (n == name) {
            v = std::move(value);
            return 0;
        }
    }
    if (p.values.size() < debug_most) p.values.emplace_back(name, std::move(value));
    return 0;
}

int print_lines(lua_State* l) {
    const int n = lua_gettop(l);
    std::string line;
    for (int i = 1; i <= n; ++i) {
        std::size_t length = 0;
        const char* s = luaL_tolstring(l, i, &length);
        if (i > 1) line += '\t';
        line.append(s, length);
        lua_pop(l, 1);
    }
    plugin_of(l).add_line(cut(std::move(line), 1000));
    return 0;
}

// --- Train, Track --------------------------------------------------------------

int wire_number(lua_State* l) {
    const double n = check_finite(l, 2);
    if (n < 1.0 || n > wire_count || n != std::floor(n)) luaL_argerror(l, 2, ui::trf("a wire's number from 1 to %d expected", wire_count).c_str());
    return static_cast<int>(n) - 1;
}

int train_wire(lua_State* l) {
    check_self(l, "Train", "Wire");
    lua_pushnumber(l, plugin_of(l).wires_now[static_cast<std::size_t>(wire_number(l))]);
    return 1;
}

int train_set_wire(lua_State* l) {
    check_self(l, "Train", "SetWire");
    const int n = wire_number(l);
    double value = 0.0;
    if (lua_isboolean(l, 3)) value = lua_toboolean(l, 3) ? 1.0 : 0.0;
    else value = check_finite(l, 3);
    plugin_of(l).wires_next[static_cast<std::size_t>(n)] = value;
    return 0;
}

int track_items(lua_State* l) {
    raise(l, ui::tr("Track:Items comes with the trains' plugins on the server (protocol v2, step 4); this openRTS does not have it yet"));
}

// --- require ---------------------------------------------------------------------

int require_file(lua_State* l) {
    auto& v = vm_of(l);
    auto& p = *v.plugin;
    std::string name = luaL_checkstring(l, 1);
    if (name.starts_with("./")) name.erase(0, 2);
    const bool bad = name.empty() || name.find("..") != std::string::npos || name.front() == '/' || name.front() == '\\' ||
                     name.find(':') != std::string::npos || name.front() == '@';
    if (bad) raise(l, ui::trf("require(\"%s\"): a file beside the plugin expected (\"helpers\", \"lib/helpers\")", name.c_str()));
    if (!name.ends_with(".luau")) name += ".luau";
    const auto path = p.file.parent().resolve(name);
    if (!path) raise(l, ui::trf("require(\"%s\"): a file beside the plugin expected (\"helpers\", \"lib/helpers\")", name.c_str()));
    const auto key = path->key();
    if (const auto it = v.modules.find(key); it != v.modules.end()) {
        if (it->second == LUA_NOREF) raise(l, ui::trf("require(\"%s\"): the files require each other in a circle", name.c_str()));
        lua_getref(l, it->second);
        return 1;
    }
    std::string why;
    const auto text = p.vfs ? p.vfs->read(*path, &why) : std::nullopt;
    if (!text) raise(l, ui::trf("require(\"%s\"): cannot be read: %s", name.c_str(), why.c_str()));
    v.files.emplace_back(*path, *text);
    const auto chunk = script::compile(*text, std::string(path->filename()), why, live_globals);
    if (!chunk) raise(l, why);
    v.modules[key] = LUA_NOREF;
    const std::string chunk_name = "=" + std::string(path->filename());
    if (luau_load(l, chunk_name.c_str(), chunk->bytecode.data(), chunk->bytecode.size(), 0) != 0) {
        v.modules.erase(key);
        lua_error(l);
    }
    (void)script::compile_native(l);
    lua_call(l, 0, 1);
    if (lua_isnil(l, -1)) {
        lua_pop(l, 1);
        lua_pushboolean(l, 1);
    }
    v.modules[key] = lua_ref(l, -1);
    return 1;
}

// --- values to and from JSON5 (OnSave, OnLoad) -----------------------------------------

bool to_json(lua_State* l, const int index, json5::Value& out, const int depth, std::size_t& size, std::string& why) {
    if (depth > save_depth_most) {
        why = ui::tr("OnSave: its data is nested too deep");
        return false;
    }
    switch (lua_type(l, index)) {
    case LUA_TNIL: out.kind = json5::Kind::null; return true;
    case LUA_TBOOLEAN:
        out.kind = json5::Kind::boolean;
        out.boolean = lua_toboolean(l, index) != 0;
        return true;
    case LUA_TNUMBER:
        out.kind = json5::Kind::number;
        out.number = lua_tonumber(l, index);
        size += 8;
        return true;
    case LUA_TSTRING: {
        std::size_t length = 0;
        const char* s = lua_tolstring(l, index, &length);
        out.kind = json5::Kind::string;
        out.string.assign(s, length);
        size += length;
        return true;
    }
    case LUA_TTABLE: break;
    default: why = ui::trf("OnSave: a %s cannot be saved (numbers, text, yes/no and tables of them can)", luaL_typename(l, index)); return false;
    }
    const int at = lua_absindex(l, index);
    const int n = lua_objlen(l, at);
    // An array: 1..n and nothing else.
    bool array = n > 0;
    int keys = 0;
    lua_pushnil(l);
    while (lua_next(l, at) != 0) {
        ++keys;
        lua_pop(l, 1);
    }
    if (keys != n) array = false;
    if (array || keys == 0) {
        out.kind = json5::Kind::array;
        for (int i = 1; i <= n; ++i) {
            lua_rawgeti(l, at, i);
            json5::Value item;
            const bool ok = to_json(l, -1, item, depth + 1, size, why);
            lua_pop(l, 1);
            if (!ok) return false;
            out.items.push_back(std::move(item));
            if (size > save_most) break;
        }
        return true;
    }
    out.kind = json5::Kind::object;
    lua_pushnil(l);
    while (lua_next(l, at) != 0) {
        if (lua_type(l, -2) != LUA_TSTRING) {
            lua_pop(l, 2);
            why = ui::tr("OnSave: a table's keys must be text (or 1, 2, 3... for a list)");
            return false;
        }
        std::size_t length = 0;
        const char* k = lua_tolstring(l, -2, &length);
        json5::Value item;
        if (!to_json(l, -1, item, depth + 1, size, why)) {
            lua_pop(l, 2);
            return false;
        }
        size += length;
        out.members.emplace_back(std::string(k, length), std::move(item));
        lua_pop(l, 1);
        if (size > save_most) {
            lua_pop(l, 1);
            break;
        }
    }
    return true;
}

void push_json(lua_State* l, const json5::Value& v, const int depth) {
    lua_checkstack(l, 4);
    switch (v.kind) {
    case json5::Kind::null: lua_pushnil(l); return;
    case json5::Kind::boolean: lua_pushboolean(l, v.boolean); return;
    case json5::Kind::number: lua_pushnumber(l, v.number); return;
    case json5::Kind::string: lua_pushlstring(l, v.string.data(), v.string.size()); return;
    case json5::Kind::array:
        lua_createtable(l, static_cast<int>(v.items.size()), 0);
        if (depth > save_depth_most) return;
        for (std::size_t i = 0; i < v.items.size(); ++i) {
            push_json(l, v.items[i], depth + 1);
            lua_rawseti(l, -2, static_cast<int>(i + 1));
        }
        return;
    case json5::Kind::object:
        lua_createtable(l, 0, static_cast<int>(v.members.size()));
        if (depth > save_depth_most) return;
        for (const auto& [k, item] : v.members) {
            lua_pushlstring(l, k.data(), k.size());
            push_json(l, item, depth + 1);
            lua_rawset(l, -3);
        }
        return;
    }
    lua_pushnil(l);
}

// --- the table native_plugin.cpp calls --------------------------------------------

void table_destroy(void* context) {
    delete static_cast<ScriptPlugin*>(context);
}

void table_step(void* context, const double dt, const DtreTrainInputs* inputs, DtreTrainOutputs* outputs) {
    static_cast<ScriptPlugin*>(context)->step(dt, inputs, outputs);
}

int32_t table_request(void* context, const DtreHandle control, const float from, const float to) {
    return static_cast<ScriptPlugin*>(context)->request(control, from, to) ? 1 : 0;
}

void table_changed(void* context, const DtreHandle control, const float previous) {
    static_cast<ScriptPlugin*>(context)->changed(control, previous);
}

} // namespace

// --- ScriptPlugin --------------------------------------------------------------------

std::unique_ptr<ScriptVm> ScriptPlugin::make_vm(std::string& why) {
    auto v = std::make_unique<ScriptVm>();
    v->plugin = this;
    v->limit = limits.memory;
    lua_State* l = lua_newstate(allocate, v.get());
    if (!l) {
        why = ui::tr("no memory for the plugin's Luau state");
        return nullptr;
    }
    script::prepare_native(l);
    v->main = l;
    auto* callbacks = lua_callbacks(l);
    callbacks->userdata = v.get();
    callbacks->interrupt = interrupt;
    luaL_openlibs(l);
    // As a mod's: no getfenv and setfenv.
    lua_pushnil(l);
    lua_setglobal(l, "getfenv");
    lua_pushnil(l);
    lua_setglobal(l, "setfenv");
    lua_pushcfunction(l, print_lines, "print");
    lua_setglobal(l, "print");
    lua_pushcfunction(l, require_file, "require");
    lua_setglobal(l, "require");
    lua_pushcfunction(l, show_message, "ShowMessage");
    lua_setglobal(l, "ShowMessage");
    lua_pushcfunction(l, param, "Param");
    lua_setglobal(l, "Param");
    lua_pushcfunction(l, debug_value, "Debug");
    lua_setglobal(l, "Debug");
    lua_createtable(l, 0, 3);
    set_function(l, "Switch", cab_switch);
    set_function(l, "SetSwitch", cab_set_switch);
    set_function(l, "Display", cab_display);
    lua_setglobal(l, "Cab");
    lua_createtable(l, 0, 1);
    set_function(l, "Post", sound_post);
    lua_setglobal(l, "Sound");
    lua_createtable(l, 0, 2);
    set_function(l, "Wire", train_wire);
    set_function(l, "SetWire", train_set_wire);
    lua_setglobal(l, "Train");
    lua_createtable(l, 0, 1);
    set_function(l, "Items", track_items);
    lua_setglobal(l, "Track");
    // Engine, Loco, a display: userdata with their fields.
    const auto metatable = [l](const int tag, const char* type, lua_CFunction index, lua_CFunction newindex) {
        lua_createtable(l, 0, 4);
        lua_pushcfunction(l, index, "__index");
        lua_setfield(l, -2, "__index");
        lua_pushcfunction(l, newindex, "__newindex");
        lua_setfield(l, -2, "__newindex");
        lua_pushstring(l, type);
        lua_setfield(l, -2, "__type");
        lua_pushstring(l, "locked");
        lua_setfield(l, -2, "__metatable");
        lua_setreadonly(l, -1, true);
        lua_setuserdatametatable(l, tag);
    };
    metatable(tag_engine, "Engine", engine_index, engine_newindex);
    metatable(tag_loco, "Loco", loco_index, loco_newindex);
    metatable(tag_display, "Display", display_index, display_newindex);
    lua_newuserdatataggedwithmetatable(l, sizeof(int), tag_engine);
    lua_setglobal(l, "Engine");
    lua_newuserdatataggedwithmetatable(l, sizeof(int), tag_loco);
    lua_setglobal(l, "Loco");
    lua_newtable(l);
    v->displays_ref = lua_ref(l, -1);
    lua_pop(l, 1);
    luaL_sandbox(l);
    lua_State* t = lua_newthread(l);
    v->thread_ref = lua_ref(l, -1);
    lua_pop(l, 1);
    luaL_sandboxthread(t);
    v->thread = t;
    return v;
}

bool ScriptPlugin::call(ScriptVm& v, const int args, const int results, const std::uint64_t limit_ops, std::string& why) {
    lua_State* t = v.thread;
    const int base = lua_gettop(t) - args;
    lua_pushcfunction(t, traceback, "traceback");
    lua_insert(t, base);
    v.ops_limit = limit_ops > UINT64_MAX - v.ops ? UINT64_MAX : v.ops + limit_ops;
    v.deadline = Clock::now() + limits.hang;
    const int result = lua_pcall(t, args, results, base);
    v.ops_limit = UINT64_MAX;
    v.deadline = Clock::time_point::max();
    if (result != LUA_OK) {
        std::size_t length = 0;
        const char* m = lua_tolstring(t, -1, &length);
        why = m ? std::string(m, length) : std::string(ui::tr("not enough memory"));
        if (result == LUA_ERRMEM) why = ui::trf("its memory is full (%zu MB at most)", limits.memory >> 20);
        lua_settop(t, base - 1);
        return false;
    }
    lua_remove(t, base);
    return true;
}

bool ScriptPlugin::run_file(ScriptVm& v, std::string& why) {
    std::string read_error;
    const auto text = vfs ? vfs->read(file, &read_error) : std::nullopt;
    if (!text) {
        why = ui::trf("%s: cannot be read: %s", file.str().c_str(), read_error.c_str());
        return false;
    }
    v.files.emplace_back(file, *text);
    const auto chunk = script::compile(*text, std::string(file.filename()), why, live_globals);
    if (!chunk) return false;
    const std::string chunk_name = "=" + std::string(file.filename());
    if (luau_load(v.thread, chunk_name.c_str(), chunk->bytecode.data(), chunk->bytecode.size(), 0) != 0) {
        why = lua_isstring(v.thread, -1) ? lua_tostring(v.thread, -1) : file.str();
        lua_pop(v.thread, 1);
        return false;
    }
    (void)script::compile_native(v.thread);
    return call(v, 0, 0, limits.start_ops, why);
}

bool ScriptPlugin::push_function(const char* name) {
    if (!vm) return false;
    lua_getglobal(vm->thread, name);
    if (lua_isfunction(vm->thread, -1)) return true;
    lua_pop(vm->thread, 1);
    return false;
}

void ScriptPlugin::fail(const std::string& why) {
    if (failed) return;
    failed = true;
    error = why;
    journal(ui::trf("train plugin %s: %s; the car's default module drives it now", file.str().c_str(), why.c_str()));
    post_message(ui::trf("Train plugin %s stopped: %s", std::string(file.filename()).c_str(), first_line(why).c_str()));
    publish(true);
    vm.reset(); // its memory back
}

void ScriptPlugin::refill_tokens() {
    const auto now = Clock::now();
    const double s = std::chrono::duration<double>(now - tokens_at).count();
    tokens_at = now;
    message_tokens = std::min(10.0, message_tokens + s * limits.messages_a_second);
    line_tokens = std::min(200.0, line_tokens + s * limits.lines_a_second);
}

void ScriptPlugin::add_line(std::string text) {
    lines.push_back(text);
    while (lines.size() > lines_kept) lines.pop_front();
    refill_tokens();
    if (line_tokens < 1.0) {
        ++lines_dropped;
        return;
    }
    line_tokens -= 1.0;
    if (lines_dropped > 0) {
        journal(ui::trf("train plugin %s: %zu lines not written (too many a second)", file.str().c_str(), lines_dropped));
        lines_dropped = 0;
    }
    journal("[" + file.str() + "] " + text);
}

std::string ScriptPlugin::control_name(const DtreHandle h) const {
    const auto& c = loco->cab().controls();
    return h >= 0 && static_cast<std::size_t>(h) < c.size() ? c[static_cast<std::size_t>(h)].name : std::string();
}

void ScriptPlugin::step(const double dt, const DtreTrainInputs* in, DtreTrainOutputs* out) {
    const auto now = Clock::now();
    if (now >= next_check) {
        next_check = now + std::chrono::seconds(1);
        check_files();
    }
    if (in) {
        if (have_speed && dt > 0.0) acceleration = (in->speed - last_speed) / dt;
        last_speed = in->speed;
        have_speed = true;
        inputs = *in;
    }
    sounds_this_step = 0;
    if (!failed && vm) {
        // Over its average of operations: this step is skipped, the train
        // goes on with what the plugin gave last (§1.6). Counted, not
        // timed: the same steps are skipped on any computer.
        constexpr double alpha = 1.0 / 64.0;
        if (average_ops > limits.step_average_ops) {
            skipping = true;
            ++skipped;
            average_ops *= 1.0 - alpha;
            average_ms *= 1.0 - alpha;
        } else {
            skipping = false;
            int n = 1;
            lua_getglobal(vm->thread, "StepRate");
            if (lua_isnumber(vm->thread, -1)) {
                const double rate = lua_tonumber(vm->thread, -1);
                if (rate > 0.0 && std::isfinite(rate)) n = std::clamp(static_cast<int>(std::ceil(dt * rate - 1e-9)), 1, sub_steps_most);
            }
            lua_pop(vm->thread, 1);
            const double cpu_start = core::thread_cpu_ms();
            const std::uint64_t ops_start = vm->ops;
            std::uint64_t ops = 0;
            for (int k = 0; k < n && !failed; ++k) {
                wires_now = wires_next;
                if (!push_function("OnStep")) break;
                lua_pushnumber(vm->thread, dt / n);
                std::string why;
                const bool ok = call(*vm, 1, 0, limits.call_ops, why);
                ops = vm->ops - ops_start;
                if (!ok) fail(why);
            }
            average_ops += (static_cast<double>(ops) - average_ops) * alpha;
            ++steps;
            // The load guard, apart from the above: the processor's time.
            const double ms = core::thread_cpu_ms() - cpu_start;
            average_ms += (ms - average_ms) * alpha;
            if (!failed && average_ms > limits.step_cpu_most_ms) {
                fail(ui::trf("its steps take %.2f ms of the processor on average (at most %.2f ms): stopped to spare the game", average_ms,
                             limits.step_cpu_most_ms));
            } else if (!failed && average_ms > limits.step_cpu_ms && !warned_cpu) {
                warned_cpu = true;
                journal(ui::trf("train plugin %s: its steps take %.2f ms of the processor on average (over %.2f ms): it loads the game", file.str().c_str(),
                                average_ms, limits.step_cpu_ms));
            } else if (average_ms < limits.step_cpu_ms * 0.5) {
                warned_cpu = false;
            }
        }
    }
    if (out) {
        const auto size = out->size;
        *out = engine;
        out->size = size;
    }
    publish(false);
}

bool ScriptPlugin::request(const DtreHandle control, const float from, const float to) {
    if (failed || !push_function("OnSwitchRequest")) return true;
    const auto name = control_name(control);
    lua_pushlstring(vm->thread, name.data(), name.size());
    lua_pushnumber(vm->thread, from);
    lua_pushnumber(vm->thread, to);
    std::string why;
    if (!call(*vm, 3, 1, limits.call_ops, why)) {
        fail(why);
        return true;
    }
    // Only false refuses (a handler that returns nothing lets it move).
    const bool refused = lua_isboolean(vm->thread, -1) && !lua_toboolean(vm->thread, -1);
    lua_pop(vm->thread, 1);
    return !refused;
}

void ScriptPlugin::changed(const DtreHandle control, const float previous) {
    if (failed || !push_function("OnSwitched")) return;
    const auto name = control_name(control);
    lua_pushlstring(vm->thread, name.data(), name.size());
    lua_pushnumber(vm->thread, previous);
    std::string why;
    if (!call(*vm, 2, 0, limits.call_ops, why)) fail(why);
}

std::string ScriptPlugin::save_text() {
    if (failed || !push_function("OnSave")) return {};
    std::string why;
    if (!call(*vm, 0, 1, limits.start_ops, why)) {
        fail(why);
        return {};
    }
    json5::Value value;
    std::size_t size = 0;
    const bool ok = to_json(vm->thread, -1, value, 0, size, why);
    lua_pop(vm->thread, 1);
    if (!ok) {
        add_line(why);
        return {};
    }
    auto text = json5::write(value);
    if (text.size() > save_most) {
        add_line(ui::trf("OnSave: its data is over %zu KB and is not kept", save_most >> 10));
        return {};
    }
    return text;
}

void ScriptPlugin::load_text(const std::string_view text) {
    if (failed || text.empty()) return;
    const auto parsed = json5::parse(text);
    if (!parsed.ok() || !push_function("OnLoad")) return;
    push_json(vm->thread, *parsed.value, 0);
    std::string why;
    if (!call(*vm, 1, 0, limits.start_ops, why)) fail(why);
    publish(true);
}

// Its files changed (the VFS's generation moved and one of them reads
// otherwise): a new VM from them; started, it takes over with the old one's
// OnSave() data in its OnLoad(data). A file that does not compile or run
// leaves the old one running.
void ScriptPlugin::check_files() {
    if (!vfs || failed || !vm) return;
    const auto g = vfs->generation();
    if (g == generation) return;
    generation = g;
    bool differ = false;
    for (const auto& [path, text] : vm->files) {
        const auto now = vfs->read(path);
        if (!now || *now != text) {
            differ = true;
            break;
        }
    }
    if (!differ) return;
    const auto data = save_text();
    if (failed) return;
    std::string why;
    auto fresh = make_vm(why);
    if (fresh && !run_file(*fresh, why)) fresh.reset();
    if (!fresh) {
        reload_error = why;
        journal(ui::trf("train plugin %s: its new file is not taken: %s", file.str().c_str(), why.c_str()));
        publish(true);
        return;
    }
    vm = std::move(fresh);
    control_names.clear();
    indicator_names.clear();
    reload_error.clear();
    ++reloads;
    load_text(data);
    journal(ui::trf("train plugin %s: read anew", file.str().c_str()));
    publish(true);
}

void ScriptPlugin::publish(const bool now) {
    const auto at = Clock::now();
    if (!now && at < next_status) return;
    next_status = at + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(limits.status_s));
    std::lock_guard lock(status->mutex);
    auto& s = status->status;
    s.file = file.str();
    s.engine = loco->definition() ? loco->definition()->name : std::string();
    s.failed = failed;
    s.skipping = skipping;
    s.error = failed ? error : reload_error;
    s.step_ops = average_ops;
    s.step_ops_limit = limits.step_average_ops;
    s.step_ms = average_ms;
    s.step_limit_ms = limits.step_cpu_ms;
    s.memory = vm ? vm->used : 0;
    s.memory_limit = limits.memory;
    s.steps = steps;
    s.skipped = skipped;
    s.reloads = reloads;
    s.values = values;
    s.lines.assign(lines.begin(), lines.end());
}

// --- detail ---------------------------------------------------------------------------

namespace detail {

const DtreTrainPlugin& script_table() {
    static const DtreTrainPlugin table{.size = sizeof(DtreTrainPlugin),
                                       .api_version = DTRE_TRAIN_API_VERSION,
                                       .name = "Luau",
                                       .create = nullptr,
                                       .destroy = table_destroy,
                                       .step = table_step,
                                       .control_request = table_request,
                                       .control_changed = table_changed};
    return table;
}

void* script_create(NativeLocomotive& loco, std::shared_ptr<const core::Vfs> vfs, const core::VirtualPath& file, std::string& error) {
    auto p = std::make_unique<ScriptPlugin>();
    p->loco = &loco;
    p->vfs = std::move(vfs);
    p->file = file;
    p->limits = script_limits();
    p->engine.size = sizeof(DtreTrainOutputs);
    p->engine.independent_brake = -1.0f;
    p->engine.equalising = -1.0f;
    p->engine.ep_value = -1.0f;
    p->engine.brake_systems = 1;
    p->inputs.size = sizeof(DtreTrainInputs);
    p->inputs.flags = DTRE_INPUT_PLAYER | DTRE_INPUT_MASTER;
    p->generation = p->vfs ? p->vfs->generation() : 0;
    p->vm = p->make_vm(error);
    if (!p->vm || !p->run_file(*p->vm, error)) return nullptr;
    if (p->push_function("OnInit") && !p->call(*p->vm, 0, 0, p->limits.start_ops, error)) return nullptr;
    {
        std::lock_guard lock(registry_mutex());
        registry().push_back(p->status);
    }
    p->publish(true);
    return p.release();
}

bool script_failed(const void* context) noexcept {
    return static_cast<const ScriptPlugin*>(context)->failed;
}

std::string script_failure(const void* context) {
    return static_cast<const ScriptPlugin*>(context)->error;
}

std::string script_save(void* context) {
    return static_cast<ScriptPlugin*>(context)->save_text();
}

void script_load(void* context, const std::string_view text) {
    static_cast<ScriptPlugin*>(context)->load_text(text);
}

} // namespace detail

} // namespace openrts::trainplugin
