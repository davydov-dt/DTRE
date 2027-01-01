// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Native modules (docs/mods-api.md, "Native modules"; the modules' side is
// sdk/native/openrts_luau.h): a mod's own DLL that its Luau code loads with
// require("@native/<name>"). The DLL does not link Luau: it gets a table of
// this file's functions and works with the values through it.
//
// A native module is a program with the whole computer's rights, so:
//  - it loads only from a mod installed by hand in MODS_OPENRTS (a server's
//    mod's part at a player never brings one: its module is looked for in
//    the player's own installed copy of that mod);
//  - only with the setting on (NativePolicy::enabled, off by default);
//  - only when this very file (its SHA-256) was confirmed.
// The DLL is loaded from a copy (the file in the mod can be rebuilt while
// the game runs) and unloaded when its mod is closed or reloaded.
//
// No Luau error crosses the DLL: every host function catches what the
// Luau API raises and gives 0 back with the reason; what may call the
// mods' code or metamethods runs under lua_pcall.
#include "host_internal.hpp"

#include <openrts_luau.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <openrts/core/core.hpp>
#include <openrts/core/sha256.hpp>
#include <openrts/script/luau.hpp>
#include <openrts/ui/text.hpp>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <dlfcn.h>
#include <signal.h>
#include <unistd.h>
#endif

namespace openrts::mods {

using ui::tr;
using ui::trf;

namespace {

#if defined(_WIN32)
constexpr const char* platform_suffix = ".win64.dll";
#elif defined(__APPLE__)
constexpr const char* platform_suffix = ".macos.dylib";
#else
constexpr const char* platform_suffix = ".linux64.so";
#endif

[[noreturn]] void raise(lua_State* l, const std::string& message) {
    luaL_error(l, "%s", message.c_str());
}

struct NativeLib;

// A module's own object: this header, then its bytes (16-aligned).
struct ObjectHeader {
    NativeLib* lib;
    const DtreLuauType* type; // compared only: the DLL may be gone
    void (*finalize)(DtreLuauState*, void*);
    void* payload;
    ObjectHeader* previous;
    ObjectHeader* next;
    bool finalized;
};

// A module's function as Luau holds it (the closure's upvalue).
struct FunctionRecord {
    NativeLib* lib;
    DtreLuauFunction function;
    void* data;
};

// One DLL loaded for one mod's version. Kept until the host goes: the
// closures and objects Luau still holds point at it and find it closed.
struct NativeLib {
    ModHost::Impl* impl = nullptr;
    std::size_t mod = 0; // its key
    std::string mod_id, name, file, folder, hash;
    std::filesystem::path shadow;
    void* handle = nullptr;
    const DtreLuauModule* module = nullptr;
    bool closed = false, close_pending = false;
    int active = 0; // its calls on the stack now
    std::deque<std::string> names; // the closures' debug names (Luau keeps the pointers)
    struct Kind {
        int meta = LUA_NOREF, methods = LUA_NOREF;
    };
    std::map<const DtreLuauType*, Kind> kinds;
    std::map<std::uint32_t, int> refs;
    std::uint32_t next_ref = 1;
    std::map<std::string, int> callers; // "o:Name(...)" by the method's name
    ObjectHeader* objects = nullptr;
};

// One call's values as the host has them.
struct State : DtreLuauState {
    lua_State* l = nullptr;
    NativeLib* lib = nullptr;
    int base = 0;         // the stack's index under the call's first value
    bool limited = false; // a finalizer or close(): unref, log, time, clock only
    std::string error;    // why the last host function failed
    std::string raised;   // error()'s text
    std::string text;     // type_name's
};

} // namespace

struct NativeModules {
    ModHost::NativePolicy policy;
    std::vector<std::unique_ptr<NativeLib>> libs;
    std::vector<ModHost::NativeModule> seen;
    std::size_t copies = 0;
    bool swept = false;
};

namespace {

const DtreLuauHost& host_table();

Mod* mod_by_key(const ModHost::Impl& impl, const std::size_t key) {
    return key < impl.keyed.size() ? impl.keyed[key] : nullptr;
}

State& state_of(DtreLuauState* raw) {
    return *static_cast<State*>(raw);
}

// The stack's own index of a module's one; 0: no value there.
int absolute(const State& s, const int index) {
    const int top = lua_gettop(s.l);
    if (index > 0) return s.base + index <= top ? s.base + index : 0;
    if (index < 0) return top + 1 + index > s.base ? top + 1 + index : 0;
    return 0;
}

// A host function's body: what the Luau API raises becomes 0 and the
// reason, the stack as it was.
template <typename Body>
auto guarded(DtreLuauState* raw, Body&& body) -> decltype(body(state_of(raw))) {
    auto& s = state_of(raw);
    s.error.clear();
    if (s.limited) {
        s.error = tr("in a finalizer and in close() only unref, log, time and clock work");
        return {};
    }
    const int top = lua_gettop(s.l);
    try {
        if (!lua_checkstack(s.l, 8)) {
            s.error = tr("the stack is full");
            return {};
        }
        return body(s);
    } catch (const std::exception& e) {
        s.error = e.what();
    } catch (...) {
        s.error = tr("an error that is not a text");
    }
    if (lua_gettop(s.l) > top) lua_settop(s.l, top);
    return {};
}

int fail(State& s, const char* why) {
    s.error = why;
    return 0;
}

// lua_pcall's failure: its message is the reason, the stack cut by Luau.
bool called(State& s, const int status) {
    if (status == LUA_OK) return true;
    std::size_t length = 0;
    const char* message = lua_isstring(s.l, -1) ? lua_tolstring(s.l, -1, &length) : nullptr;
    s.error = message ? std::string(message, length) : std::string(tr("an error that is not a text"));
    lua_pop(s.l, 1);
    return false;
}

ObjectHeader* object_at(lua_State* l, const int index) {
    return static_cast<ObjectHeader*>(lua_touserdatatagged(l, index, tag_native));
}

void unlink(ObjectHeader& h) {
    if (h.previous) h.previous->next = h.next;
    else if (h.lib && h.lib->objects == &h) h.lib->objects = h.next;
    if (h.next) h.next->previous = h.previous;
    h.previous = h.next = nullptr;
}

// Once for each object: when Luau collects it or its module is closed.
void finalize(lua_State* l, ObjectHeader& h) {
    if (h.finalized) return;
    h.finalized = true;
    unlink(h);
    if (!h.finalize || !h.lib || h.lib->closed) return;
    State s;
    s.host = &host_table();
    s.l = l;
    s.lib = h.lib;
    s.limited = true;
    try {
        h.finalize(&s, h.payload);
    } catch (...) {
    }
}

void object_collected(lua_State* l, void* memory) {
    finalize(l, *static_cast<ObjectHeader*>(memory));
}

// --- the stack -----------------------------------------------------------------

int h_top(DtreLuauState* raw) {
    const auto& s = state_of(raw);
    return lua_gettop(s.l) - s.base;
}

int h_set_top(DtreLuauState* raw, const int top) {
    return guarded(raw, [top](State& s) {
        if (top < 0) return fail(s, tr("no value at that index"));
        const int now = lua_gettop(s.l) - s.base;
        if (top > now && !lua_checkstack(s.l, top - now)) return fail(s, tr("the stack is full"));
        lua_settop(s.l, s.base + top);
        return 1;
    });
}

int h_push_copy(DtreLuauState* raw, const int index) {
    return guarded(raw, [index](State& s) {
        const int at = absolute(s, index);
        if (!at) return fail(s, tr("no value at that index"));
        lua_pushvalue(s.l, at);
        return 1;
    });
}

int h_remove(DtreLuauState* raw, const int index) {
    return guarded(raw, [index](State& s) {
        const int at = absolute(s, index);
        if (!at) return fail(s, tr("no value at that index"));
        lua_remove(s.l, at);
        return 1;
    });
}

int h_type(DtreLuauState* raw, const int index) {
    auto& s = state_of(raw);
    const int at = absolute(s, index);
    if (!at) return DTRE_LUAU_NONE;
    switch (lua_type(s.l, at)) {
    case LUA_TNIL: return DTRE_LUAU_NIL;
    case LUA_TBOOLEAN: return DTRE_LUAU_BOOLEAN;
    case LUA_TNUMBER: return DTRE_LUAU_NUMBER;
    case LUA_TSTRING: return DTRE_LUAU_STRING;
    case LUA_TVECTOR: return DTRE_LUAU_VECTOR;
    case LUA_TBUFFER: return DTRE_LUAU_BUFFER;
    case LUA_TTABLE: return DTRE_LUAU_TABLE;
    case LUA_TFUNCTION: return DTRE_LUAU_FUNCTION;
    case LUA_TUSERDATA:
        if (object_at(s.l, at)) return DTRE_LUAU_USERDATA;
        if (lua_userdatatag(s.l, at) == tag_vector) return DTRE_LUAU_VECTOR;
        return DTRE_LUAU_OBJECT;
    default: return DTRE_LUAU_OBJECT;
    }
}

const char* h_type_name(DtreLuauState* raw, const int index) {
    return guarded(raw, [index](State& s) -> const char* {
        const int at = absolute(s, index);
        if (!at) return "no value";
        s.text = luaL_typename(s.l, at);
        if (lua_type(s.l, at) == LUA_TUSERDATA && luaL_getmetafield(s.l, at, "__type")) {
            if (lua_type(s.l, -1) == LUA_TSTRING) s.text = lua_tostring(s.l, -1);
            lua_pop(s.l, 1);
        }
        return s.text.c_str();
    });
}

// --- reading -------------------------------------------------------------------

int h_to_boolean(DtreLuauState* raw, const int index) {
    auto& s = state_of(raw);
    const int at = absolute(s, index);
    return at && lua_toboolean(s.l, at) ? 1 : 0;
}

int h_to_number(DtreLuauState* raw, const int index, double* out) {
    auto& s = state_of(raw);
    const int at = absolute(s, index);
    if (!at || lua_type(s.l, at) != LUA_TNUMBER) return 0;
    if (out) *out = lua_tonumber(s.l, at);
    return 1;
}

const char* h_to_string(DtreLuauState* raw, const int index, size_t* length) {
    auto& s = state_of(raw);
    const int at = absolute(s, index);
    if (!at || lua_type(s.l, at) != LUA_TSTRING) return nullptr;
    std::size_t size = 0;
    const char* bytes = lua_tolstring(s.l, at, &size);
    if (length) *length = size;
    return bytes;
}

int h_to_vector(DtreLuauState* raw, const int index, double out[3]) {
    auto& s = state_of(raw);
    const int at = absolute(s, index);
    if (!at || !out) return 0;
    if (to_vector(s.l, at, out)) return 1;
    if (const float* f = lua_tovector(s.l, at)) {
        out[0] = f[0];
        out[1] = f[1];
        out[2] = f[2];
        return 1;
    }
    return 0;
}

void* h_to_buffer(DtreLuauState* raw, const int index, size_t* size) {
    auto& s = state_of(raw);
    const int at = absolute(s, index);
    if (!at) return nullptr;
    std::size_t length = 0;
    void* bytes = lua_tobuffer(s.l, at, &length);
    if (bytes && size) *size = length;
    return bytes;
}

void* h_to_userdata(DtreLuauState* raw, const int index, const DtreLuauType* type) {
    auto& s = state_of(raw);
    const int at = absolute(s, index);
    auto* h = at ? object_at(s.l, at) : nullptr;
    if (!h || h->finalized || h->lib != s.lib || h->type != type) return nullptr;
    return h->payload;
}

// --- pushing -------------------------------------------------------------------

int h_push_nil(DtreLuauState* raw) {
    return guarded(raw, [](State& s) {
        lua_pushnil(s.l);
        return 1;
    });
}

int h_push_boolean(DtreLuauState* raw, const int value) {
    return guarded(raw, [value](State& s) {
        lua_pushboolean(s.l, value != 0);
        return 1;
    });
}

int h_push_number(DtreLuauState* raw, const double value) {
    return guarded(raw, [value](State& s) {
        lua_pushnumber(s.l, value);
        return 1;
    });
}

int h_push_string(DtreLuauState* raw, const char* bytes, const size_t length) {
    return guarded(raw, [bytes, length](State& s) {
        lua_pushlstring(s.l, bytes ? bytes : "", bytes ? length : 0);
        return 1;
    });
}

int h_push_vector(DtreLuauState* raw, const double x, const double y, const double z) {
    return guarded(raw, [x, y, z](State& s) {
        push_vector(s.l, x, y, z);
        return 1;
    });
}

void* h_push_buffer(DtreLuauState* raw, const size_t size) {
    return guarded(raw, [size](State& s) -> void* {
        void* bytes = lua_newbuffer(s.l, size);
        if (bytes && size) std::memset(bytes, 0, size);
        return bytes;
    });
}

int h_push_table(DtreLuauState* raw) {
    return guarded(raw, [](State& s) {
        lua_newtable(s.l);
        return 1;
    });
}

int native_call(lua_State* l);

int h_push_function(DtreLuauState* raw, const DtreLuauFunction function, void* data, const char* name) {
    return guarded(raw, [function, data, name](State& s) {
        if (!function) return fail(s, tr("a function expected"));
        auto* record = static_cast<FunctionRecord*>(lua_newuserdata(s.l, sizeof(FunctionRecord)));
        *record = {s.lib, function, data};
        s.lib->names.emplace_back(s.lib->name + "." + (name && *name ? name : "?"));
        lua_pushcclosurek(s.l, native_call, s.lib->names.back().c_str(), 1, nullptr);
        return 1;
    });
}

// The kind's metatable and its methods' table, made when first asked for.
NativeLib::Kind* kind_of(State& s, const DtreLuauType* type) {
    if (!type || type->size < sizeof(std::uint32_t) + sizeof(const char*)) {
        s.error = tr("not a kind of this module's objects");
        return nullptr;
    }
    auto [it, made] = s.lib->kinds.try_emplace(type);
    if (made) {
        lua_newtable(s.l); // the methods
        lua_createtable(s.l, 0, 3);
        lua_pushvalue(s.l, -2);
        lua_setfield(s.l, -2, "__index");
        lua_pushstring(s.l, type->name && *type->name ? type->name : s.lib->name.c_str());
        lua_setfield(s.l, -2, "__type");
        lua_pushstring(s.l, "locked");
        lua_setfield(s.l, -2, "__metatable");
        it->second.meta = lua_ref(s.l, -1);
        it->second.methods = lua_ref(s.l, -2);
        lua_pop(s.l, 2);
    }
    return &it->second;
}

void* h_push_userdata(DtreLuauState* raw, const size_t size, const DtreLuauType* type) {
    return guarded(raw, [size, type](State& s) -> void* {
        const auto* kind = kind_of(s, type);
        if (!kind) return nullptr;
        if (size > (std::size_t{1} << 30)) {
            s.error = tr("the object is too large");
            return nullptr;
        }
        const std::size_t whole = sizeof(ObjectHeader) + size + 16;
        auto* memory = static_cast<unsigned char*>(lua_newuserdatatagged(s.l, whole, tag_native));
        std::memset(memory, 0, whole);
        auto* h = reinterpret_cast<ObjectHeader*>(memory);
        const auto address = reinterpret_cast<std::uintptr_t>(memory + sizeof(ObjectHeader));
        h->payload = reinterpret_cast<void*>((address + 15u) & ~std::uintptr_t{15});
        h->lib = s.lib;
        h->type = type;
        h->finalize = type->size >= sizeof(DtreLuauType) ? type->finalize : nullptr;
        h->next = s.lib->objects;
        if (h->next) h->next->previous = h;
        s.lib->objects = h;
        lua_getref(s.l, kind->meta);
        lua_setmetatable(s.l, -2);
        return h->payload;
    });
}

int h_push_methods(DtreLuauState* raw, const DtreLuauType* type) {
    return guarded(raw, [type](State& s) {
        const auto* kind = kind_of(s, type);
        if (!kind) return 0;
        lua_getref(s.l, kind->methods);
        return 1;
    });
}

// --- tables, as they are -------------------------------------------------------

int table_at(State& s, const int index) {
    const int at = absolute(s, index);
    if (!at || !lua_istable(s.l, at)) {
        s.error = tr("a table expected");
        return 0;
    }
    return at;
}

int h_get_field(DtreLuauState* raw, const int table, const char* name) {
    return guarded(raw, [table, name](State& s) {
        const int at = table_at(s, table);
        if (!at || !name) return 0;
        lua_rawgetfield(s.l, at, name);
        return 1;
    });
}

int h_set_field(DtreLuauState* raw, const int table, const char* name) {
    return guarded(raw, [table, name](State& s) {
        const int at = table_at(s, table);
        if (!at || !name || lua_gettop(s.l) <= s.base) return 0;
        lua_rawsetfield(s.l, at, name);
        return 1;
    });
}

int h_get_index(DtreLuauState* raw, const int table, const int n) {
    return guarded(raw, [table, n](State& s) {
        const int at = table_at(s, table);
        if (!at) return 0;
        lua_rawgeti(s.l, at, n);
        return 1;
    });
}

int h_set_index(DtreLuauState* raw, const int table, const int n) {
    return guarded(raw, [table, n](State& s) {
        const int at = table_at(s, table);
        if (!at || lua_gettop(s.l) <= s.base) return 0;
        lua_rawseti(s.l, at, n);
        return 1;
    });
}

int h_get(DtreLuauState* raw, const int table) {
    return guarded(raw, [table](State& s) {
        const int at = table_at(s, table);
        if (!at || lua_gettop(s.l) <= s.base) return 0;
        lua_rawget(s.l, at);
        return 1;
    });
}

int h_set(DtreLuauState* raw, const int table) {
    return guarded(raw, [table](State& s) {
        const int at = table_at(s, table);
        if (!at || lua_gettop(s.l) < s.base + 2) return 0;
        lua_rawset(s.l, at);
        return 1;
    });
}

int h_length(DtreLuauState* raw, const int index, size_t* out) {
    return guarded(raw, [index, out](State& s) {
        const int at = absolute(s, index);
        if (!at) return fail(s, tr("no value at that index"));
        std::size_t length = 0;
        switch (lua_type(s.l, at)) {
        case LUA_TTABLE:
        case LUA_TSTRING: length = static_cast<std::size_t>(lua_objlen(s.l, at)); break;
        case LUA_TBUFFER: (void)lua_tobuffer(s.l, at, &length); break;
        default: return fail(s, tr("a table expected"));
        }
        if (out) *out = length;
        return 1;
    });
}

int h_next(DtreLuauState* raw, const int table, int* position) {
    return guarded(raw, [table, position](State& s) {
        const int at = table_at(s, table);
        if (!at || !position) return 0;
        const int next = lua_rawiter(s.l, at, *position);
        if (next < 0) return 0;
        *position = next;
        return 1;
    });
}

// --- the mods' API -------------------------------------------------------------

int import_thunk(lua_State* l) {
    auto& impl = impl_of(l);
    Mod* mod = impl.mod_of(l);
    if (!mod) raise(l, tr("a native module's call outside a mod"));
    impl.push_module(l, *mod, luaL_checkstring(l, 1));
    return 1;
}

int index_thunk(lua_State* l) {
    lua_gettable(l, 1);
    return 1;
}

// The value at 1, the object at 2, the key at 3.
int newindex_thunk(lua_State* l) {
    lua_pushvalue(l, 3);
    lua_pushvalue(l, 1);
    lua_settable(l, 2);
    return 0;
}

int h_import(DtreLuauState* raw, const char* module) {
    return guarded(raw, [module](State& s) {
        if (!module) return 0;
        lua_pushcfunction(s.l, import_thunk, "import");
        lua_pushstring(s.l, module);
        return called(s, lua_pcall(s.l, 1, 1, 0)) ? 1 : 0;
    });
}

int h_get_member(DtreLuauState* raw, const int object, const char* name) {
    return guarded(raw, [object, name](State& s) {
        const int at = absolute(s, object);
        if (!at || !name) return fail(s, tr("no value at that index"));
        lua_pushcfunction(s.l, index_thunk, "get_member");
        lua_pushvalue(s.l, at);
        lua_pushstring(s.l, name);
        return called(s, lua_pcall(s.l, 2, 1, 0)) ? 1 : 0;
    });
}

int h_set_member(DtreLuauState* raw, const int object, const char* name) {
    return guarded(raw, [object, name](State& s) {
        const int at = absolute(s, object);
        const int top = lua_gettop(s.l);
        if (!at || !name || top <= s.base || at == top) return fail(s, tr("no value at that index"));
        lua_pushcfunction(s.l, newindex_thunk, "set_member");
        lua_insert(s.l, top); // under the value
        lua_pushvalue(s.l, at);
        lua_pushstring(s.l, name);
        return called(s, lua_pcall(s.l, 3, 0, 0)) ? 1 : 0;
    });
}

bool identifier(const char* name) {
    if (!name || !*name) return false;
    for (const char* c = name; *c; ++c) {
        const bool letter = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || *c == '_';
        if (!letter && !(c != name && *c >= '0' && *c <= '9')) return false;
        if (c - name > 64) return false;
    }
    return true;
}

// function(o, ...) return o:Name(...) end: a method goes as it does from
// Luau (handles answer __namecall, not __index).
bool push_caller(State& s, const char* name) {
    if (!identifier(name)) return fail(s, tr("a method's name expected")) != 0;
    if (const auto it = s.lib->callers.find(name); it != s.lib->callers.end()) {
        lua_getref(s.l, it->second);
        return true;
    }
    std::string error;
    const auto chunk = script::compile("return function(o, ...) return o:" + std::string(name) + "(...) end", "=native", error);
    if (!chunk) {
        s.error = error;
        return false;
    }
    if (luau_load(s.l, "=native", chunk->bytecode.data(), chunk->bytecode.size(), 0) != 0) return called(s, LUA_ERRRUN);
    if (!called(s, lua_pcall(s.l, 0, 1, 0))) return false;
    s.lib->callers[name] = lua_ref(s.l, -1);
    return true;
}

int h_call_method(DtreLuauState* raw, const int object, const char* name, const int arguments, const int results) {
    return guarded(raw, [object, name, arguments, results](State& s) {
        const int at = absolute(s, object);
        if (!at || arguments < 0 || lua_gettop(s.l) - s.base < arguments || at > lua_gettop(s.l) - arguments)
            return fail(s, tr("no value at that index"));
        if (!push_caller(s, name)) return 0;
        lua_insert(s.l, -(arguments + 1)); // the caller under the arguments
        lua_pushvalue(s.l, at);
        lua_insert(s.l, -(arguments + 1)); // the object first of them
        return called(s, lua_pcall(s.l, arguments + 1, results < 0 ? LUA_MULTRET : results, 0)) ? 1 : 0;
    });
}

int h_call(DtreLuauState* raw, const int arguments, const int results) {
    return guarded(raw, [arguments, results](State& s) {
        if (arguments < 0 || lua_gettop(s.l) - s.base < arguments + 1) return fail(s, tr("no value at that index"));
        return called(s, lua_pcall(s.l, arguments, results < 0 ? LUA_MULTRET : results, 0)) ? 1 : 0;
    });
}

// --- values kept between calls -------------------------------------------------

uint32_t h_ref(DtreLuauState* raw, const int index) {
    return guarded(raw, [index](State& s) -> uint32_t {
        const int at = absolute(s, index);
        if (!at) {
            s.error = tr("no value at that index");
            return 0;
        }
        const auto id = s.lib->next_ref++;
        s.lib->refs[id] = lua_ref(s.l, at);
        return id;
    });
}

int h_push_ref(DtreLuauState* raw, const uint32_t ref) {
    return guarded(raw, [ref](State& s) {
        const auto it = s.lib->refs.find(ref);
        if (it == s.lib->refs.end()) return fail(s, tr("no such ref"));
        lua_getref(s.l, it->second);
        return 1;
    });
}

void h_unref(DtreLuauState* raw, const uint32_t ref) {
    auto& s = state_of(raw);
    if (!s.lib || s.lib->closed) return;
    const auto it = s.lib->refs.find(ref);
    if (it == s.lib->refs.end()) return;
    lua_unref(s.l, it->second);
    s.lib->refs.erase(it);
}

// --- errors, the journal, the time ---------------------------------------------

int h_error(DtreLuauState* raw, const char* text) {
    state_of(raw).raised = text && *text ? text : tr("an error that is not a text");
    return -1;
}

const char* h_last_error(DtreLuauState* raw) {
    return state_of(raw).error.c_str();
}

void h_log(DtreLuauState* raw, const int level, const char* text) {
    auto& s = state_of(raw);
    if (!s.lib || !text) return;
    auto& impl = *s.lib->impl;
    Mod* mod = mod_by_key(impl, s.lib->mod);
    if (!mod) return;
    try {
        impl.note(*mod, level == DTRE_LUAU_ERROR ? LogLevel::error : level == DTRE_LUAU_WARNING ? LogLevel::warning : LogLevel::info,
                  s.lib->name + ": " + text);
    } catch (...) {
    }
}

double h_time(DtreLuauState* raw) {
    const auto& s = state_of(raw);
    return s.lib ? s.lib->impl->current.now : 0.0;
}

double h_clock(DtreLuauState*) {
    static const auto began = Clock::now();
    return std::chrono::duration<double>(Clock::now() - began).count();
}

const char* h_folder(DtreLuauState* raw) {
    const auto& s = state_of(raw);
    return s.lib ? s.lib->folder.c_str() : "";
}

const DtreLuauHost& host_table() {
    static const DtreLuauHost table = [] {
        DtreLuauHost h{};
        h.size = sizeof(DtreLuauHost);
        h.api_version = DTRE_LUAU_API_VERSION;
        h.top = h_top;
        h.set_top = h_set_top;
        h.push_copy = h_push_copy;
        h.remove = h_remove;
        h.type = h_type;
        h.type_name = h_type_name;
        h.to_boolean = h_to_boolean;
        h.to_number = h_to_number;
        h.to_string = h_to_string;
        h.to_vector = h_to_vector;
        h.to_buffer = h_to_buffer;
        h.to_userdata = h_to_userdata;
        h.push_nil = h_push_nil;
        h.push_boolean = h_push_boolean;
        h.push_number = h_push_number;
        h.push_string = h_push_string;
        h.push_vector = h_push_vector;
        h.push_buffer = h_push_buffer;
        h.push_table = h_push_table;
        h.push_function = h_push_function;
        h.push_userdata = h_push_userdata;
        h.push_methods = h_push_methods;
        h.get_field = h_get_field;
        h.set_field = h_set_field;
        h.get_index = h_get_index;
        h.set_index = h_set_index;
        h.get = h_get;
        h.set = h_set;
        h.length = h_length;
        h.next = h_next;
        h.import = h_import;
        h.get_member = h_get_member;
        h.set_member = h_set_member;
        h.call_method = h_call_method;
        h.call = h_call;
        h.ref = h_ref;
        h.push_ref = h_push_ref;
        h.unref = h_unref;
        h.error = h_error;
        h.last_error = h_last_error;
        h.log = h_log;
        h.time = h_time;
        h.clock = h_clock;
        h.folder = h_folder;
        return h;
    }();
    return table;
}

// --- a module's life -----------------------------------------------------------

void close_lib(ModHost::Impl& impl, NativeLib& lib);

// A native call is not interrupted: its time is seen after it. One that ran
// past the call's real time has the mod's code stopped at its next step and
// the mod paused when the call ends (Impl::call), as a hung script's.
void after_call(ModHost::Impl& impl, NativeLib& lib) {
    if (impl.depth > 0 && impl.deadline != Clock::time_point::max() && impl.deadline != Clock::time_point::min() && Clock::now() > impl.deadline) {
        impl.deadline = Clock::time_point::min();
        impl.hung = true;
        if (!impl.timed_out) impl.timed_out = impl.running;
    }
    if (lib.active == 0 && lib.close_pending) close_lib(impl, lib);
}

// A module's function called from Luau.
int native_call(lua_State* l) {
    auto* record = static_cast<FunctionRecord*>(lua_touserdata(l, lua_upvalueindex(1)));
    auto& impl = impl_of(l);
    if (!record || !record->lib || record->lib->closed)
        raise(l, trf("native module %s is closed (its mod was unloaded or reloaded)", record && record->lib ? record->lib->name.c_str() : "?"));
    auto& lib = *record->lib;
    State s;
    s.host = &host_table();
    s.l = l;
    s.lib = &lib;
    int results = -1;
    ++lib.active;
    try {
        results = record->function(&s, record->data);
    } catch (const std::exception& e) {
        s.raised = e.what();
    } catch (...) {
        s.raised = tr("an error that is not a text");
    }
    --lib.active;
    after_call(impl, lib);
    if (results < 0 || results > lua_gettop(l)) {
        const std::string why = !s.raised.empty() ? s.raised : !s.error.empty() ? s.error : std::string(tr("an error that is not a text"));
        raise(l, lib.name + ": " + why);
    }
    return results;
}

void free_library(NativeLib& lib) {
    if (!lib.handle) return;
#ifdef _WIN32
    FreeLibrary(static_cast<HMODULE>(lib.handle));
#else
    dlclose(lib.handle);
#endif
    lib.handle = nullptr;
    std::error_code ignored;
    std::filesystem::remove(lib.shadow, ignored);
}

void close_lib(ModHost::Impl& impl, NativeLib& lib) {
    if (lib.closed) return;
    if (lib.active > 0) {
        lib.close_pending = true; // its call is on the stack: when it is back
        return;
    }
    lua_State* l = impl.main;
    // Its objects still alive, then its own last word.
    while (lib.objects) finalize(l, *lib.objects);
    if (lib.module && lib.module->size >= offsetof(DtreLuauModule, close) + sizeof(lib.module->close) && lib.module->close) {
        State s;
        s.host = &host_table();
        s.l = l;
        s.lib = &lib;
        s.limited = true;
        try {
            lib.module->close(&s);
        } catch (...) {
        }
    }
    for (const auto& [_, ref] : lib.refs) lua_unref(l, ref);
    lib.refs.clear();
    for (const auto& [_, kind] : lib.kinds) {
        lua_unref(l, kind.meta);
        lua_unref(l, kind.methods);
    }
    lib.kinds.clear();
    for (const auto& [_, ref] : lib.callers) lua_unref(l, ref);
    lib.callers.clear();
    lib.closed = true;
    lib.module = nullptr;
    free_library(lib);
    if (Mod* mod = mod_by_key(impl, lib.mod)) impl.note(*mod, LogLevel::info, trf("native module %s closed", lib.name.c_str()));
}

// --- finding and checking a module's file --------------------------------------

struct Found {
    ModHost::NativeModule status;
    std::string bytes;
    std::string folder;
    bool ok = false;
};

std::string side_folder(const ModHost::Impl& impl) {
    return impl.side == Side::server ? "native/server" : "native/client";
}

std::uint32_t le(const std::string& bytes, const std::size_t at, const std::size_t width) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < width; ++i) value |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + i])) << (8 * i);
    return value;
}

// The file looked at before the system is asked to load it: a file that is
// no library of this platform, or one cut short (a copy not finished, a
// download broken off), is told plainly here. The system's own answer to
// such a file is a window on the screen ("Bad Image") that waits for a
// click. "": it is a whole library for this openRTS.
std::string image_problem(const std::string& bytes) {
#if defined(_WIN32)
    if (bytes.size() < 0x40 || bytes[0] != 'M' || bytes[1] != 'Z') return tr("it is not a Windows DLL");
    const std::size_t pe = le(bytes, 0x3c, 4);
    // "PE\0\0", the file header (20 bytes), the optional header's magic.
    if (pe > bytes.size() || bytes.size() - pe < 26 || bytes.compare(pe, 4, std::string("PE\0\0", 4)) != 0) return tr("it is not a Windows DLL");
    const std::uint32_t machine = le(bytes, pe + 4, 2), sections = le(bytes, pe + 6, 2), optional = le(bytes, pe + 20, 2);
    const std::uint32_t characteristics = le(bytes, pe + 22, 2);
#if defined(_M_ARM64)
    constexpr std::uint32_t wanted = 0xaa64;
#else
    constexpr std::uint32_t wanted = 0x8664;
#endif
    if (machine != wanted || optional < 2 || le(bytes, pe + 24, 2) != 0x20b) return tr("it is built for another processor (a 64-bit DLL of this one is needed)");
    if (!(characteristics & 0x2000) || !(characteristics & 0x0002)) return tr("it is a program, not a DLL");
    // Every section's bytes are in the file.
    const std::size_t table = pe + 24 + optional;
    if (table > bytes.size() || (bytes.size() - table) / 40 < sections) return tr("the file is cut short");
    for (std::uint32_t i = 0; i < sections; ++i) {
        const std::size_t at = table + std::size_t{40} * i;
        const std::uint64_t size = le(bytes, at + 16, 4), from = le(bytes, at + 20, 4);
        if (size != 0 && from + size > bytes.size()) return tr("the file is cut short");
    }
    return {};
#elif defined(__APPLE__)
    if (bytes.size() < 32 || le(bytes, 0, 4) != 0xfeedfacf) return tr("it is not a 64-bit library of this system");
    return {};
#else
    // ELF, 64-bit, a shared object.
    if (bytes.size() < 64 || bytes.compare(0, 4, "\x7f" "ELF") != 0 || bytes[4] != 2 || le(bytes, 16, 2) != 3) return tr("it is not a 64-bit library of this system");
    return {};
#endif
}

// The module's file, its hash, and whether the rules let it load.
Found find_module(ModHost::Impl& impl, const Mod& mod, const std::string& name) {
    Found out;
    auto& status = out.status;
    status.mod = mod.id();
    status.name = name;
    const auto& policy = impl.native->policy;
    const std::string file = name + platform_suffix;
    const std::string inside = side_folder(impl) + "/" + file;
    const auto refuse = [&](const ModHost::NativeState state, std::string why) {
        status.state = state;
        status.why = std::move(why);
        return out;
    };
    if (impl.servers_mods || mod.source.from == "server") {
        // A server's mod's part: nothing it brought is a program here. Its
        // module is the player's own, of the same mod installed by hand.
        const auto own = policy.installed.empty() ? std::filesystem::path() : policy.installed / mod.id() / "native" / "client" / file;
        status.file = core::path_text(std::filesystem::path(own.empty() ? std::filesystem::path("MODS_OPENRTS") / mod.id() / "native" / "client" / file : own).make_preferred());
        std::error_code ec;
        if (own.empty() || !std::filesystem::is_regular_file(own, ec))
            return refuse(ModHost::NativeState::missing,
                          trf("native module %s is needed: it is never downloaded from a server; install mod %s with it yourself (%s)", name.c_str(),
                              mod.id().c_str(), status.file.c_str()));
        std::ifstream in(own, std::ios::binary);
        out.bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        out.folder = core::path_text(own.parent_path());
    } else {
        if (mod.source.from != "MODS_OPENRTS")
            return refuse(ModHost::NativeState::refused,
                          trf("native module %s: native modules load only from a mod installed in MODS_OPENRTS by hand (this one is from %s)",
                              name.c_str(), mod.source.from.c_str()));
        status.file = core::path_text((mod.source.location / std::filesystem::path(inside)).make_preferred());
        const auto path = core::VirtualPath::parse(inside);
        std::string error;
        auto bytes = path ? mod.source.files->read(*path, &error) : std::nullopt;
        if (!bytes) return refuse(ModHost::NativeState::missing, trf("native module %s: %s is not there", name.c_str(), status.file.c_str()));
        out.bytes = std::move(*bytes);
        if (!mod.source.archive) out.folder = core::path_text(mod.source.location / std::filesystem::path(side_folder(impl)));
    }
    status.hash = core::sha256_hex(out.bytes);
    // Not a library, or not a whole one: said before anything is asked of
    // the player (there is nothing to confirm in it).
    if (const auto problem = image_problem(out.bytes); !problem.empty())
        return refuse(ModHost::NativeState::refused, trf("native module %s: %s cannot be loaded: %s", name.c_str(), status.file.c_str(), problem.c_str()));
    if (!policy.enabled)
        return refuse(ModHost::NativeState::off,
                      trf("native module %s: mods' native modules are off: turn on \"Mods' native modules\" in the Scripts window (a server: the key "
                          "--native-modules)",
                          name.c_str()));
    if (std::find(policy.allowed.begin(), policy.allowed.end(), status.hash) == policy.allowed.end())
        return refuse(ModHost::NativeState::unconfirmed,
                      trf("native module %s (SHA-256 %s) is not confirmed: confirm this file in the Scripts window (a server: mod native allow <hash>, or "
                          "the key --native-module <hash>)",
                          name.c_str(), status.hash.c_str()));
    status.state = ModHost::NativeState::allowed;
    out.ok = true;
    return out;
}

void remember(ModHost::Impl& impl, const ModHost::NativeModule& status) {
    auto& seen = impl.native->seen;
    const auto at = std::find_if(seen.begin(), seen.end(), [&](const ModHost::NativeModule& m) { return m.mod == status.mod && m.name == status.name; });
    if (at == seen.end()) seen.push_back(status);
    else *at = status;
}

bool live_lib(const ModHost::Impl& impl, const std::string& mod, const std::string& name, const std::string& hash) {
    for (const auto& lib : impl.native->libs) {
        if (!lib->closed && lib->mod_id == mod && lib->name == name && lib->hash == hash) return true;
    }
    return false;
}

std::uint64_t process_id() {
#ifdef _WIN32
    return GetCurrentProcessId();
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

// Whether the folder <base>/<process id> is of a game still running: its
// copies are left alone (one written a moment ago is not loaded yet, so
// removing it would fail that game's load).
bool process_runs(const std::string& id) {
    std::uint64_t pid = 0;
    for (const char c : id) {
        if (c < '0' || c > '9') return false;
        pid = pid * 10 + static_cast<std::uint64_t>(c - '0');
    }
    if (id.empty() || pid == 0) return false;
#ifdef _WIN32
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!process) return GetLastError() == ERROR_ACCESS_DENIED; // there, not ours to ask
    DWORD code = 0;
    const bool runs = GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
    CloseHandle(process);
    return runs;
#else
    return kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
#endif
}

// The copy the DLL is loaded from: the mod's own file stays free to be
// rebuilt. Copies of games that ended are swept once.
std::filesystem::path shadow_copy(ModHost::Impl& impl, const std::string& name, const std::string& hash, const std::string& bytes, std::string& error) {
    auto& native = *impl.native;
    std::error_code ec;
    auto base = native.policy.shadow;
    if (base.empty()) base = std::filesystem::temp_directory_path(ec) / "openrts-native";
    const auto own = base / std::to_string(process_id());
    if (!std::exchange(native.swept, true)) {
        for (const auto& entry : std::filesystem::directory_iterator(base, ec)) {
            if (entry.path() != own && !process_runs(entry.path().filename().string())) std::filesystem::remove_all(entry.path(), ec);
        }
    }
    std::filesystem::create_directories(own, ec);
    const std::string suffix = platform_suffix;
    const auto path = own / (name + "." + hash.substr(0, 8) + "." + std::to_string(native.copies++) + suffix.substr(suffix.rfind('.')));
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    // Written whole and closed before it is loaded: never a file still
    // being written.
    if (!out || std::filesystem::file_size(path, ec) != bytes.size() || ec) {
        std::filesystem::remove(path, ec);
        error = core::path_text(path);
        return {};
    }
    return path;
}

} // namespace

void open_native(ModHost::Impl& impl) {
    impl.native = std::make_shared<NativeModules>();
    lua_setuserdatadtor(impl.main, tag_native, object_collected);
}

// What the mod names in mod.json5, checked as the mod starts: the "Scripts"
// window and `mods` show each file's hash before anything is loaded.
void native_declared(ModHost::Impl& impl, const Mod& mod) {
    if (!impl.native) return;
    std::erase_if(impl.native->seen, [&](const ModHost::NativeModule& m) { return m.mod == mod.id(); });
    for (const auto& name : mod.source.manifest.native) {
        auto found = find_module(impl, mod, name);
        // What runs already (a reload's old version, the rules set anew).
        if (!found.status.hash.empty() && live_lib(impl, mod.id(), name, found.status.hash)) {
            found.status.state = ModHost::NativeState::loaded;
            found.status.why.clear();
        }
        // A module the mod ships for the other side only (no file here):
        // not a line of this side's list until the mod asks for it. A
        // server's mod here is told all the same: the player may want to
        // install it.
        const bool servers = impl.servers_mods || mod.source.from == "server";
        if (found.status.state == ModHost::NativeState::missing && !servers) continue;
        remember(impl, found.status);
    }
}

void native_require(lua_State* l, ModHost::Impl& impl, Mod& mod, const std::string& name) {
    const std::string key = "@native/" + name;
    if (const auto it = mod.modules.find(key); it != mod.modules.end() && it->second != LUA_NOREF) {
        lua_getref(l, it->second);
        return;
    }
    if (!mod.source.manifest.has(Permission::native) || !mod.source.manifest.has_native(name))
        raise(l, trf("require(\"@native/%s\"): the mod does not name this native module (mod.json5: native, and the permission \"native\")", name.c_str()));
    auto found = find_module(impl, mod, name);
    const auto refuse = [&](const ModHost::NativeState state, std::string why) {
        found.status.state = state;
        found.status.why = why;
        remember(impl, found.status);
        raise(l, why);
    };
    if (!found.ok) {
        remember(impl, found.status);
        raise(l, found.status.why);
    }
    std::string error;
    const auto shadow = shadow_copy(impl, name, found.status.hash, found.bytes, error);
    if (shadow.empty()) refuse(ModHost::NativeState::refused, trf("native module %s: its copy was not written (%s)", name.c_str(), error.c_str()));
    auto owned = std::make_unique<NativeLib>();
    auto& lib = *owned;
    lib.impl = &impl;
    lib.mod = mod.key;
    lib.mod_id = mod.id();
    lib.name = name;
    lib.file = found.status.file;
    lib.folder = found.folder;
    lib.hash = found.status.hash;
    lib.shadow = shadow;
    DtreLuauModuleEntry entry = nullptr;
#ifdef _WIN32
    // A file the system cannot load (a damaged image, a DLL it needs that
    // is not there) is an error code here, not the system's window on the
    // screen waiting for a click: this thread's error mode for the load.
    DWORD mode_before = 0;
    const BOOL mode_set = SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &mode_before);
    lib.handle = LoadLibraryExW(shadow.wstring().c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);
    const auto load_error = static_cast<unsigned long>(GetLastError());
    if (mode_set) SetThreadErrorMode(mode_before, nullptr);
    if (!lib.handle) {
        const auto code = load_error;
        std::error_code ignored;
        std::filesystem::remove(shadow, ignored);
        refuse(ModHost::NativeState::refused, trf("native module %s: the system did not load it (error %lu)", name.c_str(), code));
    }
    entry = reinterpret_cast<DtreLuauModuleEntry>(reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(lib.handle), "dtre_luau_module")));
    if (!entry) entry = reinterpret_cast<DtreLuauModuleEntry>(reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(lib.handle), "orts_luau_module")));
#else
    lib.handle = dlopen(shadow.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib.handle) {
        std::error_code ignored;
        std::filesystem::remove(shadow, ignored);
        refuse(ModHost::NativeState::refused, trf("native module %s: the system did not load it (error %lu)", name.c_str(), 0ul));
    }
    entry = reinterpret_cast<DtreLuauModuleEntry>(dlsym(lib.handle, "dtre_luau_module"));
    if (!entry) entry = reinterpret_cast<DtreLuauModuleEntry>(dlsym(lib.handle, "orts_luau_module"));
#endif
    const auto unload = [&](std::string why) {
        free_library(lib);
        refuse(ModHost::NativeState::refused, std::move(why));
    };
    if (!entry) unload(trf("native module %s: it has no export dtre_luau_module", name.c_str()));
    const DtreLuauModule* module = nullptr;
    try {
        module = entry(DTRE_LUAU_API_VERSION);
    } catch (...) {
    }
    const unsigned its_version = module && module->size >= 2 * sizeof(std::uint32_t) ? module->api_version : 0;
    if (!module || module->size < offsetof(DtreLuauModule, open) + sizeof(module->open) || !module->open || its_version < 1 ||
        its_version > DTRE_LUAU_API_VERSION)
        unload(trf("native module %s: it does not work with this openRTS (its API version %u, the host's %u)", name.c_str(), its_version,
                   static_cast<unsigned>(DTRE_LUAU_API_VERSION)));
    lib.module = module;
    impl.native->libs.push_back(std::move(owned));
    // Its open(): the module's value, kept as a required file's is.
    State s;
    s.host = &host_table();
    s.l = l;
    s.lib = &lib;
    s.base = lua_gettop(l);
    int results = -1;
    ++lib.active;
    try {
        results = module->open(&host_table(), &s);
    } catch (const std::exception& e) {
        s.raised = e.what();
    } catch (...) {
        s.raised = tr("an error that is not a text");
    }
    --lib.active;
    after_call(impl, lib);
    if (results < 1 || lua_gettop(l) - s.base < results) {
        std::string why = !s.raised.empty() ? s.raised : !s.error.empty() ? s.error : std::string(tr("its open() gave no value"));
        lua_settop(l, s.base);
        close_lib(impl, lib);
        refuse(ModHost::NativeState::refused, trf("native module %s: %s", name.c_str(), why.c_str()));
    }
    lua_settop(l, s.base + 1); // its first value
    mod.modules[key] = lua_ref(l, -1);
    found.status.state = ModHost::NativeState::loaded;
    found.status.why.clear();
    remember(impl, found.status);
    impl.note(mod, LogLevel::info, trf("native module %s loaded (SHA-256 %s)", name.c_str(), lib.hash.c_str()));
}

void native_mod_gone(ModHost::Impl& impl, Mod& mod) {
    if (!impl.native) return;
    for (std::size_t n = 0; n < impl.native->libs.size(); ++n) {
        auto& lib = *impl.native->libs[n];
        if (lib.mod != mod.key || lib.closed) continue;
        close_lib(impl, lib);
        // The list keeps the file and its hash: confirmed, not loaded now.
        if (live_lib(impl, lib.mod_id, lib.name, lib.hash)) continue;
        // (A reload's new build is another file: its line stays as it is.)
        for (auto& m : impl.native->seen) {
            if (m.mod == lib.mod_id && m.name == lib.name && m.hash == lib.hash && m.state == ModHost::NativeState::loaded)
                m.state = ModHost::NativeState::allowed;
        }
    }
}

// The host goes: every module closed before Luau's state is.
void native_close_all(ModHost::Impl& impl) {
    if (!impl.native) return;
    for (auto& lib : impl.native->libs) {
        lib->active = 0;
        close_lib(impl, *lib);
    }
}

void ModHost::set_native(NativePolicy policy) {
    if (!impl_->native) return;
    for (auto& hash : policy.allowed) hash = core::fold_case(hash);
    impl_->native->policy = std::move(policy);
    for (const auto& mod : impl_->mods) native_declared(*impl_, *mod);
}

std::vector<ModHost::NativeModule> ModHost::native_modules() const {
    return impl_->native ? impl_->native->seen : std::vector<NativeModule>{};
}

} // namespace openrts::mods
