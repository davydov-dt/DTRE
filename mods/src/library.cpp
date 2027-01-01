// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The engine's modules of stage 1 (docs/mods-api.md §6.1, §6.2, §6.3's
// coordinates, §6.4's description of types), events (§4.4), commands (§4.5)
// and how they are applied (§2.3 - §2.5).

#include "host_internal.hpp"

#include <algorithm>
#include <cmath>
#include <set>

#include <openrts/ui/text.hpp>

namespace openrts::mods {

using ui::tr;
using ui::trf;

// The mod version a module's function belongs to (its first upvalue, the
// version's key); an error once a reload replaced it.
Mod& upvalue_mod(lua_State* l) {
    return impl_of(l).live(l, static_cast<std::size_t>(lua_tonumber(l, lua_upvalueindex(1))));
}

namespace {

[[noreturn]] void raise(lua_State* l, const std::string& message) {
    luaL_error(l, "%s", message.c_str());
}


// --- events ----------------------------------------------------------------

EventUserdata& check_event(lua_State* l) {
    auto* e = static_cast<EventUserdata*>(lua_touserdatatagged(l, 1, tag_event));
    if (!e) luaL_typeerror(l, 1, "Event");
    return *e;
}

void push_connection(lua_State* l, const std::uint64_t event, const std::uint64_t connection) {
    auto* c = static_cast<ConnectionUserdata*>(lua_newuserdatataggedwithmetatable(l, sizeof(ConnectionUserdata), tag_connection));
    c->event = event;
    c->connection = connection;
}

int connect(lua_State* l, const bool once) {
    auto& impl = impl_of(l);
    const auto& e = check_event(l);
    luaL_checktype(l, 2, LUA_TFUNCTION);
    const auto it = impl.events.find(e.event);
    if (it == impl.events.end()) {
        // A finished command's Finished: nothing fires any more.
        push_connection(l, 0, 0);
        return 1;
    }
    auto& data = it->second;
    if (data.side == EventSide::server && impl.side == Side::client)
        raise(l, trf("%s is the server's: ask the server through net", data.name.c_str()));
    if (data.side == EventSide::client && impl.side == Side::server) raise(l, trf("%s is the players' (client/)", data.name.c_str()));
    // The handler is the connecting mod's (its code runs on its thread).
    Mod* running = impl.mod_of(l);
    auto& owner = running ? *running : impl.live(l, e.mod);
    if (owner.retired) raise(l, trf("mod %s was reloaded: this function is its old version's (reload the mods that use it)", owner.id().c_str()));
    if (owner.connection_count >= impl.limits.connections)
        raise(l, trf("over %zu event handlers at once (the limit)", impl.limits.connections));
    ++owner.connection_count;
    const auto id = impl.new_id();
    lua_pushvalue(l, 2);
    data.connections.push_back({.id = id, .mod = owner.key, .function = lua_ref(l, -1), .once = once});
    lua_pop(l, 1);
    push_connection(l, e.event, id);
    return 1;
}

int event_connect(lua_State* l) { return connect(l, false); }
int event_once(lua_State* l) { return connect(l, true); }

int event_namecall(lua_State* l) {
    int atom = atom_none;
    const char* name = lua_namecallatom(l, &atom);
    if (atom == atom_connect) return connect(l, false);
    if (atom == atom_once) return connect(l, true);
    raise(l, trf("Event has no method '%s'", name ? name : "?"));
}

int event_index(lua_State* l) {
    check_event(l);
    const std::string_view key = luaL_checkstring(l, 2);
    if (key == "Connect") lua_pushcfunction(l, event_connect, "Connect");
    else if (key == "Once") lua_pushcfunction(l, event_once, "Once");
    else raise(l, trf("Event has no member '%s'", std::string(key).c_str()));
    return 1;
}

int event_tostring(lua_State* l) {
    const auto& e = check_event(l);
    const auto& events = impl_of(l).events;
    const auto it = events.find(e.event);
    lua_pushstring(l, ("Event " + (it == events.end() ? std::string("(finished)") : it->second.name)).c_str());
    return 1;
}

ConnectionUserdata& check_connection(lua_State* l) {
    auto* c = static_cast<ConnectionUserdata*>(lua_touserdatatagged(l, 1, tag_connection));
    if (!c) luaL_typeerror(l, 1, "Connection");
    return *c;
}

Connection* find_connection(ModHost::Impl& impl, const ConnectionUserdata& c) {
    const auto it = impl.events.find(c.event);
    if (it == impl.events.end()) return nullptr;
    for (auto& connection : it->second.connections) {
        if (connection.id == c.connection) return &connection;
    }
    return nullptr;
}

int connection_disconnect(lua_State* l) {
    auto& impl = impl_of(l);
    const auto& c = check_connection(l);
    const auto it = impl.events.find(c.event);
    if (it == impl.events.end()) return 0;
    std::erase_if(it->second.connections, [&](const Connection& x) {
        if (x.id != c.connection) return false;
        lua_unref(l, x.function);
        if (auto& n = impl.by_key(x.mod).connection_count; n > 0) --n;
        return true;
    });
    return 0;
}

int connection_namecall(lua_State* l) {
    int atom = atom_none;
    const char* name = lua_namecallatom(l, &atom);
    if (atom == atom_disconnect) return connection_disconnect(l);
    raise(l, trf("Connection has no method '%s'", name ? name : "?"));
}

int connection_index(lua_State* l) {
    const auto& c = check_connection(l);
    const std::string_view key = luaL_checkstring(l, 2);
    if (key == "Connected") lua_pushboolean(l, find_connection(impl_of(l), c) != nullptr);
    else if (key == "Disconnect") lua_pushcfunction(l, connection_disconnect, "Disconnect");
    else raise(l, trf("Connection has no member '%s'", std::string(key).c_str()));
    return 1;
}

// --- timers ----------------------------------------------------------------

TimerUserdata& check_timer(lua_State* l) {
    auto* t = static_cast<TimerUserdata*>(lua_touserdatatagged(l, 1, tag_timer));
    if (!t) luaL_typeerror(l, 1, "Timer");
    return *t;
}

int timer_cancel(lua_State* l) {
    auto& impl = impl_of(l);
    const auto& t = check_timer(l);
    if (const auto it = impl.timers.find(t.timer); it != impl.timers.end()) {
        lua_unref(l, it->second.function);
        if (auto& n = impl.by_key(it->second.mod).timer_count; n > 0) --n;
        impl.timers.erase(it);
    }
    return 0;
}

int timer_namecall(lua_State* l) {
    int atom = atom_none;
    const char* name = lua_namecallatom(l, &atom);
    if (atom == atom_cancel) return timer_cancel(l);
    raise(l, trf("Timer has no method '%s'", name ? name : "?"));
}

int timer_index(lua_State* l) {
    const auto& t = check_timer(l);
    const std::string_view key = luaL_checkstring(l, 2);
    if (key == "Active") lua_pushboolean(l, impl_of(l).timers.contains(t.timer));
    else if (key == "Cancel") lua_pushcfunction(l, timer_cancel, "Cancel");
    else raise(l, trf("Timer has no member '%s'", std::string(key).c_str()));
    return 1;
}

void set_metatable(lua_State* l, const int tag, const char* type, lua_CFunction index, lua_CFunction namecall, lua_CFunction tostring) {
    lua_createtable(l, 0, 6);
    lua_pushcfunction(l, index, "__index");
    lua_setfield(l, -2, "__index");
    lua_pushcfunction(l, namecall, "__namecall");
    lua_setfield(l, -2, "__namecall");
    if (tostring) {
        lua_pushcfunction(l, tostring, "__tostring");
        lua_setfield(l, -2, "__tostring");
    }
    lua_pushstring(l, type);
    lua_setfield(l, -2, "__type");
    lua_pushstring(l, "locked");
    lua_setfield(l, -2, "__metatable");
    lua_setreadonly(l, -1, true);
    lua_setuserdatametatable(l, tag);
}

int is_valid(lua_State* l) {
    if (lua_isnoneornil(l, 1) || (lua_isboolean(l, 1) && !lua_toboolean(l, 1))) {
        lua_pushboolean(l, 0);
        return 1;
    }
    if (const auto* h = to_handle(l, 1)) {
        const auto& kinds = impl_of(l).kinds;
        lua_pushboolean(l, h->kind >= 0 && static_cast<std::size_t>(h->kind) < kinds.size() && kinds[static_cast<std::size_t>(h->kind)].find(h->id) != nullptr);
        return 1;
    }
    lua_pushboolean(l, 1);
    return 1;
}

// --- util ------------------------------------------------------------------

int util_timer(lua_State* l, const bool every) {
    auto& impl = impl_of(l);
    auto& mod = upvalue_mod(l);
    const double seconds = luaL_checknumber(l, 1);
    if (!(seconds >= 0.0) || std::isinf(seconds)) raise(l, trf("util.%s: a time in seconds, 0 or more, expected", every ? "Every" : "After"));
    luaL_checktype(l, 2, LUA_TFUNCTION);
    if (mod.timer_count >= impl.limits.timers) raise(l, trf("over %zu timers at once (the limit)", impl.limits.timers));
    ++mod.timer_count;
    const auto id = impl.new_id();
    lua_pushvalue(l, 2);
    impl.timers[id] = {.id = id, .mod = mod.key, .due = impl.current.now + seconds, .period = every ? seconds : -1.0, .function = lua_ref(l, -1)};
    lua_pop(l, 1);
    auto* t = static_cast<TimerUserdata*>(lua_newuserdatataggedwithmetatable(l, sizeof(TimerUserdata), tag_timer));
    t->timer = id;
    return 1;
}

int util_after(lua_State* l) { return util_timer(l, false); }
int util_every(lua_State* l) { return util_timer(l, true); }

std::string joined(lua_State* l) {
    std::string text;
    const int top = lua_gettop(l);
    for (int i = 1; i <= top; ++i) {
        std::size_t length = 0;
        const char* part = luaL_tolstring(l, i, &length);
        if (i > 1) text += '\t';
        text.append(part, length);
        lua_pop(l, 1);
    }
    return text;
}

int log_info(lua_State* l) {
    impl_of(l).note(upvalue_mod(l), LogLevel::info, joined(l));
    return 0;
}
int log_warn(lua_State* l) {
    impl_of(l).note(upvalue_mod(l), LogLevel::warning, joined(l));
    return 0;
}
int log_error(lua_State* l) {
    impl_of(l).note(upvalue_mod(l), LogLevel::error, joined(l));
    return 0;
}

int util_debug(lua_State* l) {
    auto& mod = upvalue_mod(l);
    const std::string name = luaL_checkstring(l, 1);
    std::size_t length = 0;
    const char* text = luaL_tolstring(l, 2, &length);
    std::string value(text, std::min<std::size_t>(length, 512));
    lua_pop(l, 1);
    for (auto& [n, v] : mod.debug) {
        if (n == name) {
            v = std::move(value);
            return 0;
        }
    }
    if (mod.debug.size() < 64) mod.debug.emplace_back(name, std::move(value));
    return 0;
}

int json5_encode(lua_State* l) {
    luaL_checkany(l, 1);
    bool strict = false, indent = false;
    if (lua_istable(l, 2)) {
        lua_getfield(l, 2, "Json");
        strict = lua_toboolean(l, -1) != 0;
        lua_getfield(l, 2, "Indent");
        indent = lua_toboolean(l, -1) != 0;
        lua_pop(l, 2);
    }
    const auto text = encode_json5(l, 1, strict, indent);
    lua_pushlstring(l, text.data(), text.size());
    return 1;
}

int json5_decode(lua_State* l) {
    std::size_t length = 0;
    const char* text = luaL_checklstring(l, 1, &length);
    const auto parsed = core::json5::parse(std::string_view(text, length));
    if (!parsed.ok()) raise(l, trf("util.Json5.Decode: %s", parsed.error.c_str()));
    push_json5(l, *parsed.value);
    return 1;
}

// Units: km/h and m/s; atm (kgf/cm², the technical atmosphere) and MPa.
constexpr double mpa_per_atm = 0.0980665;
int kmh_to_ms(lua_State* l) {
    lua_pushnumber(l, luaL_checknumber(l, 1) / 3.6);
    return 1;
}
int ms_to_kmh(lua_State* l) {
    lua_pushnumber(l, luaL_checknumber(l, 1) * 3.6);
    return 1;
}
int atm_to_mpa(lua_State* l) {
    lua_pushnumber(l, luaL_checknumber(l, 1) * mpa_per_atm);
    return 1;
}
int mpa_to_atm(lua_State* l) {
    lua_pushnumber(l, luaL_checknumber(l, 1) / mpa_per_atm);
    return 1;
}

} // namespace

void set_function(lua_State* l, const char* name, lua_CFunction function, const Mod* mod) {
    if (mod) {
        lua_pushnumber(l, static_cast<double>(mod->key));
        lua_pushcclosure(l, function, name, 1);
    } else {
        lua_pushcfunction(l, function, name);
    }
    lua_setfield(l, -2, name);
}

namespace {

// --- time ------------------------------------------------------------------

int time_now(lua_State* l) {
    lua_pushnumber(l, impl_of(l).current.now);
    return 1;
}

int time_of_day(lua_State* l) {
    lua_pushnumber(l, impl_of(l).current.time_of_day);
    return 1;
}

} // namespace

// A command's maker: the server, its permission.
Mod& command_maker(lua_State* l, const char* what, const Permission permission) {
    auto& impl = impl_of(l);
    auto& mod = upvalue_mod(l);
    if (impl.side != Side::server) raise(l, trf("%s is the server's: ask the server through net", what));
    if (!mod.source.manifest.has(permission)) raise(l, trf("the mod has no permission '%s' (mod.json5)", to_string(permission)));
    return mod;
}

namespace {

int time_set_time_of_day(lua_State* l) {
    auto& mod = command_maker(l, "time.SetTimeOfDay", Permission::time);
    const double seconds = luaL_checknumber(l, 1);
    if (!std::isfinite(seconds)) raise(l, tr("time.SetTimeOfDay: seconds since midnight expected"));
    const double day = std::fmod(std::fmod(seconds, 86400.0) + 86400.0, 86400.0);
    impl_of(l).push_command(l, mod, {.phase = 1, .kind = "time.set_time_of_day", .target = "time.time_of_day", .label = "the time of day", .arguments = {day}});
    return 1;
}

int time_set_speed(lua_State* l) {
    auto& mod = command_maker(l, "time.SetSpeed", Permission::time);
    const double speed = luaL_checknumber(l, 1);
    if (!(speed >= 1.0 && speed <= 3600.0)) raise(l, tr("time.SetSpeed: a number from 1 to 3600 expected"));
    impl_of(l).push_command(l, mod, {.phase = 1, .kind = "time.set_speed", .target = "time.speed", .label = "the clock's pace", .arguments = {speed}});
    return 1;
}

int time_set_paused(lua_State* l) {
    auto& mod = command_maker(l, "time.SetPaused", Permission::time);
    luaL_checktype(l, 1, LUA_TBOOLEAN);
    const bool paused = lua_toboolean(l, 1) != 0;
    impl_of(l).push_command(l, mod, {.phase = 1, .kind = "time.set_paused", .target = "time.paused", .label = "the pause", .arguments = {paused}});
    return 1;
}

int time_index(lua_State* l) {
    const auto& impl = impl_of(l);
    const std::string_view key = luaL_checkstring(l, 2);
    if (key == "Paused") lua_pushboolean(l, impl.current.paused);
    else if (key == "Speed") lua_pushnumber(l, impl.current.speed);
    else raise(l, trf("time has no member '%s'", std::string(key).c_str()));
    return 1;
}

// --- world (stage 1: coordinates) -------------------------------------------

constexpr double tile_size = 2048.0;

int world_to_location(lua_State* l) {
    double p[3];
    if (!to_vector(l, 1, p)) luaL_typeerror(l, 1, "Vector");
    const double tile_x = std::floor((p[0] + tile_size / 2.0) / tile_size);
    const double tile_z = std::floor((p[2] + tile_size / 2.0) / tile_size);
    push_location(l, static_cast<int>(tile_x), static_cast<int>(tile_z), p[0] - tile_x * tile_size, p[1], p[2] - tile_z * tile_size);
    return 1;
}

int world_from_location(lua_State* l) {
    double at[5];
    if (!to_location(l, 1, at)) luaL_typeerror(l, 1, "Location");
    push_vector(l, at[0] * tile_size + at[2], at[3], at[1] * tile_size + at[4]);
    return 1;
}

// --- components (the description of types) ----------------------------------

const char* kind_name(const reflect::Kind kind) {
    switch (kind) {
    case reflect::Kind::boolean: return "boolean";
    case reflect::Kind::integer: return "integer";
    case reflect::Kind::real: return "real";
    case reflect::Kind::text: return "text";
    case reflect::Kind::vector: return "vector";
    case reflect::Kind::choice: return "choice";
    case reflect::Kind::object: return "object";
    case reflect::Kind::asset: return "asset";
    case reflect::Kind::list: return "list";
    case reflect::Kind::structure: return "structure";
    }
    return "?";
}

int components_types(lua_State* l) {
    const auto& types = impl_of(l).types;
    lua_createtable(l, static_cast<int>(types.size()), 0);
    int n = 0;
    for (const auto& [name, _] : types) {
        lua_pushlstring(l, name.data(), name.size());
        lua_rawseti(l, -2, ++n);
    }
    return 1;
}

void push_text(lua_State* l, const char* key, const std::string_view text) {
    lua_pushlstring(l, text.data(), text.size());
    lua_setfield(l, -2, key);
}

int components_describe(lua_State* l) {
    const std::string_view wanted = luaL_checkstring(l, 1);
    const auto& impl = impl_of(l);
    const reflect::TypeInfo* type = nullptr;
    std::string name;
    for (const auto& [n, t] : impl.types) {
        if (n == wanted) {
            type = t;
            name = n;
            break;
        }
    }
    // A component's type answers to what every component's handle has too
    // (Set, Emit, FieldChanged); a kind of handle described by itself
    // ("Object", "Component", "Visual") is found by its name.
    const bool listed = type != nullptr;
    if (!type) {
        for (const auto& kind : impl.kinds) {
            if (kind.described && kind.name == wanted) {
                type = kind.described;
                name = kind.name;
                break;
            }
        }
    }
    if (!type) {
        lua_pushnil(l);
        return 1;
    }
    // A mod's class (stage 4): its Label and its methods.
    std::string class_label;
    std::vector<std::string> methods;
    const bool mod_class = class_description(impl, *type, class_label, methods);
    const reflect::TypeInfo* shared = listed ? component_description(impl, *type, mod_class) : nullptr;
    // The described methods and events (reflect::Method, reflect::Event), by name.
    std::set<std::string> method_names(methods.begin(), methods.end()), event_names;
    for (const auto* described : {type, shared}) {
        if (!described) continue;
        for (const auto& method : described->methods) method_names.insert(pascal_case(method.name));
        for (const auto& event : described->events) event_names.insert(pascal_case(event.name));
    }
    methods.assign(method_names.begin(), method_names.end());
    const std::vector<std::string> events(event_names.begin(), event_names.end());
    lua_createtable(l, 0, 5);
    push_text(l, "Name", name);
    push_text(l, "Label", mod_class ? std::string_view(class_label) : std::string_view(tr(type->name.c_str())));
    lua_createtable(l, static_cast<int>(type->members.size()), 0);
    int n = 0;
    for (const auto& member : type->members) {
        if (member.meta.internal) continue; // the engine's own (§4.2)
        lua_createtable(l, 0, 10);
        push_text(l, "Name", pascal_case(member.name));
        push_text(l, "Kind", kind_name(member.type.kind));
        const std::string label(member.meta.label.empty() ? std::string_view(member.name) : member.meta.label);
        push_text(l, "Label", tr(label.c_str()));
        const std::string unit(member.meta.unit);
        push_text(l, "Unit", unit.empty() ? std::string_view{} : std::string_view(tr(unit.c_str())));
        if (member.meta.min) {
            lua_pushnumber(l, *member.meta.min);
            lua_setfield(l, -2, "Min");
        }
        if (member.meta.max) {
            lua_pushnumber(l, *member.meta.max);
            lua_setfield(l, -2, "Max");
        }
        if (!member.type.choices.empty()) {
            lua_createtable(l, static_cast<int>(member.type.choices.size()), 0);
            int c = 0;
            for (const auto& [_, choice] : member.type.choices) {
                lua_pushlstring(l, choice.data(), choice.size());
                lua_rawseti(l, -2, ++c);
            }
            lua_setfield(l, -2, "Choices");
        }
        lua_pushboolean(l, member.meta.spawn);
        lua_setfield(l, -2, "Spawn");
        lua_pushboolean(l, member.meta.replicated);
        lua_setfield(l, -2, "Replicated");
        lua_pushboolean(l, member.read_only);
        lua_setfield(l, -2, "ReadOnly");
        lua_rawseti(l, -2, ++n);
    }
    lua_setfield(l, -2, "Fields");
    lua_createtable(l, static_cast<int>(methods.size()), 0);
    for (std::size_t k = 0; k < methods.size(); ++k) {
        lua_pushlstring(l, methods[k].data(), methods[k].size());
        lua_rawseti(l, -2, static_cast<int>(k + 1));
    }
    lua_setfield(l, -2, "Methods");
    lua_createtable(l, static_cast<int>(events.size()), 0);
    for (std::size_t k = 0; k < events.size(); ++k) {
        lua_pushlstring(l, events[k].data(), events[k].size());
        lua_rawseti(l, -2, static_cast<int>(k + 1));
    }
    lua_setfield(l, -2, "Events");
    return 1;
}

// --- modules' __index: what is not there ------------------------------------

int module_index(lua_State* l) {
    const char* module = lua_tostring(l, lua_upvalueindex(1));
    const std::string key = luaL_checkstring(l, 2);
    // The later stages' members: upvalue 2, name → stage.
    lua_rawgetfield(l, lua_upvalueindex(2), key.c_str());
    if (lua_isnumber(l, -1) && lua_tonumber(l, -1) == 0)
        raise(l, trf("%s.%s is planned and not built yet in this openRTS", module, key.c_str()));
    if (lua_isnumber(l, -1))
        raise(l, trf("%s.%s comes with stage %d of the mods' API; this openRTS does not have it yet", module, key.c_str(),
                     static_cast<int>(lua_tonumber(l, -1))));
    raise(l, trf("%s has no member '%s'", module, key.c_str()));
}

} // namespace

int connect_event(lua_State* l, const bool once) {
    return connect(l, once);
}

// A finished table of functions (and values) frozen, with an __index that
// says what is not there: `stages` names the members of later stages (0: of
// this stage, not built yet).
void freeze_module(lua_State* l, const char* module, const std::initializer_list<std::pair<const char*, int>> stages) {
    lua_createtable(l, 0, 2);
    lua_pushstring(l, module);
    lua_createtable(l, 0, static_cast<int>(stages.size()));
    for (const auto& [name, stage] : stages) {
        lua_pushnumber(l, stage);
        lua_setfield(l, -2, name);
    }
    lua_setreadonly(l, -1, true);
    lua_pushcclosure(l, module_index, "__index", 2);
    lua_setfield(l, -2, "__index");
    lua_pushstring(l, "locked");
    lua_setfield(l, -2, "__metatable");
    lua_setreadonly(l, -1, true);
    lua_setmetatable(l, -2);
    lua_setreadonly(l, -1, true);
}

namespace {

void freeze(lua_State* l) {
    lua_setreadonly(l, -1, true);
}

} // namespace

// --- the host's events and commands ------------------------------------------

std::uint64_t ModHost::Impl::new_event(std::string name, const EventSide who) {
    const auto id = new_id();
    events[id] = {.name = std::move(name), .side = who};
    return id;
}

void ModHost::Impl::push_event(lua_State* l, const std::uint64_t event, const std::size_t mod) {
    auto* e = static_cast<EventUserdata*>(lua_newuserdatataggedwithmetatable(l, sizeof(EventUserdata), tag_event));
    e->event = event;
    e->mod = mod;
}

void ModHost::Impl::drop_event(const std::uint64_t event) {
    const auto it = events.find(event);
    if (it == events.end()) return;
    for (auto& c : it->second.connections) {
        lua_unref(main, c.function);
        if (auto& n = by_key(c.mod).connection_count; n > 0) --n;
    }
    events.erase(it);
}

void ModHost::Impl::fire(const std::uint64_t event, const std::function<int(lua_State*)>& push, const bool step) {
    const auto found = events.find(event);
    if (found == events.end() || found->second.connections.empty()) return;
    // The mods in the load order, each one's in the order connected; a
    // handler may connect or disconnect others meanwhile.
    auto list = found->second.connections;
    std::stable_sort(list.begin(), list.end(), [this](const Connection& a, const Connection& b) { return order(a.mod) < order(b.mod); });
    for (const auto& c : list) {
        auto& mod = by_key(c.mod);
        if (mod.state != ModState::running || mod.retired) continue;
        if (step && side == Side::server && mod.tick_ops > limits.tick_most_ops) continue;
        if (step && side == Side::client && mod.throttled && frames % 2 == 1) continue;
        const auto it = events.find(event);
        if (it == events.end()) return;
        // Still connected? The ids grow as they are made and the list keeps
        // their order (erasing keeps it), so a binary search: thousands of
        // handlers cost no more than a look each.
        auto& connections = it->second.connections;
        const auto at = std::lower_bound(connections.begin(), connections.end(), c.id, [](const Connection& x, const std::uint64_t id) { return x.id < id; });
        if (at == connections.end() || at->id != c.id) continue;
        const int function = c.function;
        if (c.once) {
            connections.erase(at);
            if (mod.connection_count > 0) --mod.connection_count;
        }
        lua_getref(mod.thread, function);
        if (c.once) lua_unref(main, function);
        const int arguments = push(mod.thread);
        std::string error;
        if (!call(mod, mod.thread, arguments, 0, limits.call_ops, error)) report_error(mod, error);
    }
}

void ModHost::Impl::push_command(lua_State* l, Mod& mod, Command command, CommandRecord extra) {
    command.id = new_id();
    command.mod = mod.id();
    command.tick = current.tick;
    CommandRecord record = std::move(extra);
    record.command = std::move(command);
    record.mod = mod.key;
    record.made_slot = slots;
    record.finished = new_event("Command.Finished", EventSide::both);
    std::optional<Outcome> refused;
    if (mod.commands_tick >= limits.commands) {
        refused = Outcome{.ok = false, .refusal = Refusal::limit, .reason = trf("mod %s: over %zu commands this tick", mod.id().c_str(), limits.commands)};
        if (!mod.warned_commands) {
            mod.warned_commands = true;
            note(mod, LogLevel::warning, refused->reason);
        }
    } else {
        ++mod.commands_tick;
        // Within a mod the latest wins: the earlier one on the same thing
        // is replaced (not a method's commands done in order).
        for (auto& earlier : commands) {
            if (record.keep_all) break;
            if (!earlier.decided && earlier.mod == mod.key && earlier.command.target == record.command.target)
                decide(earlier, {.ok = false, .refusal = Refusal::conflict, .reason = tr("replaced by a later command")});
        }
    }
    lua_createtable(l, 0, 5);
    lua_pushstring(l, "queued");
    lua_setfield(l, -2, "Status");
    push_event(l, record.finished, mod.key);
    lua_setfield(l, -2, "Finished");
    lua_setreadonly(l, -1, true);
    record.table = lua_ref(l, -1);
    commands.push_back(std::move(record));
    if (refused) decide(commands.back(), *refused);
}

void ModHost::Impl::decide(CommandRecord& record, Outcome outcome) {
    record.decided = true;
    record.order = ++decisions;
    record.outcome = std::move(outcome);
    lua_State* l = main;
    lua_getref(l, record.table);
    lua_setreadonly(l, -1, false);
    lua_pushstring(l, record.outcome.ok ? "done" : "refused");
    lua_setfield(l, -2, "Status");
    if (!record.outcome.ok) {
        lua_pushstring(l, to_string(record.outcome.refusal));
        lua_setfield(l, -2, "Refusal");
        lua_pushlstring(l, record.outcome.reason.data(), record.outcome.reason.size());
        lua_setfield(l, -2, "Reason");
    }
    // What it made: Command.Result, a handle.
    if (record.outcome.ok && !record.outcome.result_kind.empty()) {
        if (const int kind = host->handle_kind(record.outcome.result_kind); kind >= 0) {
            host->push_handle(l, kind, record.outcome.result);
            lua_setfield(l, -2, "Result");
        }
    }
    lua_setreadonly(l, -1, true);
    lua_pop(l, 1);
}

void ModHost::Impl::fire_finished() {
    ++slots;
    // One no phase applied since the slot after it was made: refused.
    for (auto& r : commands) {
        if (!r.decided && r.made_slot + 1 < slots)
            decide(r, {.ok = false, .refusal = Refusal::rule, .reason = tr("its phase of the tick was not applied")});
    }
    std::vector<CommandRecord> done;
    std::erase_if(commands, [&](CommandRecord& r) {
        if (!r.decided) return false;
        done.push_back(std::move(r));
        return true;
    });
    std::sort(done.begin(), done.end(), [](const CommandRecord& a, const CommandRecord& b) { return a.order < b.order; });
    for (auto& r : done) {
        const auto& outcome = r.outcome;
        fire(r.finished, [&outcome](lua_State* l) {
            lua_pushboolean(l, outcome.ok);
            if (outcome.ok) {
                lua_pushnil(l);
                lua_pushnil(l);
            } else {
                lua_pushlstring(l, outcome.reason.data(), outcome.reason.size());
                lua_pushstring(l, to_string(outcome.refusal));
            }
            return 3;
        });
        drop_event(r.finished);
        lua_unref(main, r.table);
    }
}

namespace {

Argument argument_of(const reflect::Value& value) {
    if (const auto* b = std::get_if<bool>(&value)) return *b;
    if (const auto* i = std::get_if<std::int64_t>(&value)) return static_cast<double>(*i);
    if (const auto* d = std::get_if<double>(&value)) return *d;
    if (const auto* s = std::get_if<std::string>(&value)) return *s;
    if (const auto* v = std::get_if<reflect::Vector>(&value))
        return std::to_string((*v)[0]) + "," + std::to_string((*v)[1]) + "," + std::to_string((*v)[2]) + "," + std::to_string((*v)[3]);
    return std::monostate{};
}

// A method's arguments as one value of the tick's ledger: the same call
// again changes nothing, another is a conflict.
Argument arguments_text(const std::vector<reflect::Value>& arguments) {
    std::string out;
    for (const auto& value : arguments) {
        const auto one = argument_of(value);
        if (const auto* b = std::get_if<bool>(&one)) out += *b ? "true" : "false";
        else if (const auto* d = std::get_if<double>(&one)) out += std::to_string(*d);
        else if (const auto* s = std::get_if<std::string>(&one)) out += '"' + *s + '"';
        else out += "nil";
        out += ';';
    }
    return out;
}

} // namespace

void ModHost::apply(const int phase, World& world) {
    auto& i = *impl_;
    std::vector<std::size_t> todo;
    for (std::size_t k = 0; k < i.commands.size(); ++k) {
        if (!i.commands[k].decided && i.commands[k].command.phase == phase) todo.push_back(k);
    }
    std::stable_sort(todo.begin(), todo.end(),
                     [&](const std::size_t a, const std::size_t b) { return i.order(i.commands[a].mod) < i.order(i.commands[b].mod); });
    for (const auto k : todo) {
        auto& r = i.commands[k];
        if (r.decided) continue;
        const auto& c = r.command;
        const auto& mod = i.by_key(r.mod);
        const std::string label = tr(c.label.c_str());
        const Argument value = r.method ? arguments_text(r.arguments)
                               : r.handle_kind >= 0 ? argument_of(r.value)
                               : c.arguments.empty() ? Argument{}
                                                     : c.arguments.front();
        std::optional<Outcome> outcome;
        void* object = nullptr;
        const HandleKind* kind = r.handle_kind >= 0 ? &i.kinds[static_cast<std::size_t>(r.handle_kind)] : nullptr;
        // Rights first (§2.4): a train's control rights for the mod, against the world now.
        if (!kind) outcome = check_rights(i, r);
        // Rights: the mod's permission was checked when it was made; the
        // target's own come with its owner (world.apply). Staleness.
        if (kind) {
            object = kind->find(r.handle_id);
            if (!object) outcome = Outcome{.ok = false, .refusal = Refusal::stale, .reason = tr("the object is deleted")};
            else if (r.member && kind->version && c.version && kind->version(r.handle_id, *r.member) != *c.version)
                outcome = Outcome{.ok = false, .refusal = Refusal::stale, .reason = trf("%s changed after the command was made", label.c_str())};
        } else if (c.version) {
            if (outcome) {
            } else if (const auto now = world.version(c); now && *now != *c.version)
                outcome = Outcome{.ok = false, .refusal = Refusal::stale, .reason = trf("%s changed after the command was made", label.c_str())};
        }
        // Conflicts: the first source this tick wins; the same value is done with no change.
        bool same = false;
        if (!outcome && !r.keep_all) {
            if (const auto it = i.ledger.find(c.target); it != i.ledger.end()) {
                if (it->second.second == value) same = true;
                else
                    outcome = Outcome{.ok = false,
                                      .refusal = Refusal::conflict,
                                      .reason = trf("%s was changed this tick by %s", label.c_str(), it->second.first.c_str())};
            }
        }
        // The owner's rules and the change.
        if (!outcome && same) outcome = Outcome{};
        if (!outcome) {
            if (kind && r.method) {
                // A described method (reflect::Method) by its values.
                outcome = call_method(*kind, object, r);
            } else if (kind) {
                const auto old = kind->changed ? r.member->get(object) : reflect::Value{};
                if (!r.member->set(object, r.value)) {
                    outcome = Outcome{.ok = false, .refusal = Refusal::rule, .reason = trf("%s: the value does not fit", label.c_str())};
                } else {
                    if (kind->changed) kind->changed(r.handle_id, *r.member, old);
                    outcome = Outcome{};
                }
            } else if (auto made = objects_apply(i, r)) {
                // The world's objects (stage 4): the host's own.
                outcome = std::move(made);
            } else {
                outcome = world.apply(c);
            }
            if (outcome->ok && !r.keep_all) i.ledger[c.target] = {trf("mod %s", mod.id().c_str()), value};
        }
        i.decide(r, *outcome);
    }
}

void open_library(lua_State* l) {
    set_metatable(l, tag_event, "Event", event_index, event_namecall, event_tostring);
    set_metatable(l, tag_connection, "Connection", connection_index, connection_namecall, nullptr);
    set_metatable(l, tag_timer, "Timer", timer_index, timer_namecall, nullptr);
    lua_pushcfunction(l, is_valid, "IsValid");
    lua_setglobal(l, "IsValid");
}

void push_util(lua_State* l, ModHost::Impl&, Mod& mod) {
    lua_createtable(l, 0, 8);
    set_function(l, "After", util_after, &mod);
    set_function(l, "Every", util_every, &mod);
    lua_createtable(l, 0, 3);
    set_function(l, "Info", log_info, &mod);
    set_function(l, "Warn", log_warn, &mod);
    set_function(l, "Error", log_error, &mod);
    freeze(l);
    lua_setfield(l, -2, "Log");
    set_function(l, "Debug", util_debug, &mod);
    lua_createtable(l, 0, 2);
    set_function(l, "Encode", json5_encode);
    set_function(l, "Decode", json5_decode);
    freeze(l);
    lua_setfield(l, -2, "Json5");
    lua_createtable(l, 0, 4);
    set_function(l, "KmhToMs", kmh_to_ms);
    set_function(l, "MsToKmh", ms_to_kmh);
    set_function(l, "AtmToMPa", atm_to_mpa);
    set_function(l, "MPaToAtm", mpa_to_atm);
    freeze(l);
    lua_setfield(l, -2, "Units");
    lua_pushlstring(l, api_version.data(), api_version.size());
    lua_setfield(l, -2, "ApiVersion");
    freeze_module(l, "util");
}

void push_time(lua_State* l, ModHost::Impl& impl, Mod& mod) {
    lua_createtable(l, 0, 9);
    set_function(l, "Now", time_now);
    set_function(l, "TimeOfDay", time_of_day);
    impl.push_event(l, impl.step_event, mod.key);
    lua_setfield(l, -2, "Step");
    impl.push_event(l, impl.frame_event, mod.key);
    lua_setfield(l, -2, "Frame");
    impl.push_event(l, impl.pause_event, mod.key);
    lua_setfield(l, -2, "PauseChanged");
    set_function(l, "SetTimeOfDay", time_set_time_of_day, &mod);
    set_function(l, "SetSpeed", time_set_speed, &mod);
    set_function(l, "SetPaused", time_set_paused, &mod);
    // Paused and Speed read the world now; anything else is not there.
    lua_createtable(l, 0, 2);
    lua_pushcfunction(l, time_index, "__index");
    lua_setfield(l, -2, "__index");
    lua_pushstring(l, "locked");
    lua_setfield(l, -2, "__metatable");
    lua_setreadonly(l, -1, true);
    lua_setmetatable(l, -2);
    freeze(l);
}

void push_world(lua_State* l, ModHost::Impl& impl, Mod& mod) {
    lua_createtable(l, 0, 14);
    set_function(l, "ToLocation", world_to_location);
    set_function(l, "FromLocation", world_from_location);
    // Stage 4: the world's objects.
    add_object_members(l, impl, mod);
    // Stage 2: the route, the weather, the ground; frozen there.
    add_world_members(l, impl, mod);
}

void push_components(lua_State* l, ModHost::Impl& impl, Mod& mod) {
    lua_createtable(l, 0, 3);
    set_function(l, "Types", components_types);
    set_function(l, "Describe", components_describe);
    // Stage 5: its components' words to its code (Component:Emit, the server).
    if (impl.side == Side::server) {
        impl.push_event(l, emitted_event(impl, mod), mod.key);
        lua_setfield(l, -2, "Emitted");
    }
    freeze_module(l, "components");
}

} // namespace openrts::mods
