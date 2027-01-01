// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Vector and Location (docs/mods-api.md §4.3), JSON5 to and from Luau
// values (§6.1, util.Json5), the atoms the C functions switch on.

#include "host_internal.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

#include <openrts/core/json5.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::mods {

using ui::tr;
using ui::trf;

namespace {

std::atomic<bool> table_vectors_wanted{false};

constexpr std::string_view atom_names[] = {
    "X", "Y", "Z", "Length", "Distance", "DistanceXYZ", "Unpack", "Offset", "Add", "ToLocal",
    "TileX", "TileZ",
    "Connect", "Once", "Disconnect", "Connected", "Cancel", "Active", "GetTable", "Id",
};

struct VectorUserdata {
    double x, y, z;
};

struct LocationUserdata {
    double tile_x, tile_z; // whole numbers
    double x, y, z;
};

[[noreturn]] void raise(lua_State* l, const std::string& message) {
    luaL_error(l, "%s", message.c_str());
}

double finite_argument(lua_State* l, const int index, const char* function) {
    const double value = luaL_checknumber(l, index);
    if (!std::isfinite(value)) raise(l, trf("%s: finite numbers expected", function));
    return value;
}

double check_whole(lua_State* l, const int index, const char* function) {
    const double value = luaL_checknumber(l, index);
    if (!(value >= -2147483648.0 && value <= 2147483647.0) || std::floor(value) != value)
        raise(l, trf("%s: a tile's number is a whole number", function));
    return value;
}

void check_vector(lua_State* l, const int index, double out[3]) {
    if (!to_vector(l, index, out)) luaL_typeerror(l, index, "Vector");
}

// --- Vector's methods (both forms) -----------------------------------------

int vector_length(lua_State* l) {
    double v[3];
    check_vector(l, 1, v);
    lua_pushnumber(l, std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]));
    return 1;
}

int vector_distance(lua_State* l) {
    double a[3], b[3];
    check_vector(l, 1, a);
    check_vector(l, 2, b);
    const double dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    lua_pushnumber(l, std::sqrt(dx * dx + dy * dy + dz * dz));
    return 1;
}

int vector_distance_xyz(lua_State* l) {
    double a[3];
    check_vector(l, 1, a);
    const double dx = a[0] - luaL_checknumber(l, 2), dy = a[1] - luaL_checknumber(l, 3), dz = a[2] - luaL_checknumber(l, 4);
    lua_pushnumber(l, std::sqrt(dx * dx + dy * dy + dz * dz));
    return 1;
}

int vector_unpack(lua_State* l) {
    double v[3];
    check_vector(l, 1, v);
    lua_pushnumber(l, v[0]);
    lua_pushnumber(l, v[1]);
    lua_pushnumber(l, v[2]);
    return 3;
}

int vector_offset(lua_State* l) {
    double v[3];
    check_vector(l, 1, v);
    push_vector(l, v[0] + finite_argument(l, 2, "Vector:Offset"), v[1] + finite_argument(l, 3, "Vector:Offset"),
                v[2] + finite_argument(l, 4, "Vector:Offset"));
    return 1;
}

// p:Add(v: vector) -> Vector: a nearby offset in float metres added back.
int vector_add(lua_State* l) {
    double v[3];
    check_vector(l, 1, v);
    const float* d = lua_tovector(l, 2);
    if (!d) luaL_typeerror(l, 2, "vector");
    push_vector(l, v[0] + d[0], v[1] + d[1], v[2] + d[2]);
    return 1;
}

// p:ToLocal(origin) -> vector: float metres from a nearby origin.
int vector_to_local(lua_State* l) {
    double v[3], o[3];
    check_vector(l, 1, v);
    check_vector(l, 2, o);
    lua_pushvector(l, static_cast<float>(v[0] - o[0]), static_cast<float>(v[1] - o[1]), static_cast<float>(v[2] - o[2]));
    return 1;
}

int vector_arith_add(lua_State* l) {
    double a[3], b[3];
    check_vector(l, 1, a);
    check_vector(l, 2, b);
    push_vector(l, a[0] + b[0], a[1] + b[1], a[2] + b[2]);
    return 1;
}

int vector_arith_sub(lua_State* l) {
    double a[3], b[3];
    check_vector(l, 1, a);
    check_vector(l, 2, b);
    push_vector(l, a[0] - b[0], a[1] - b[1], a[2] - b[2]);
    return 1;
}

int vector_arith_mul(lua_State* l) {
    double v[3];
    double k = 0.0;
    if (to_vector(l, 1, v)) k = luaL_checknumber(l, 2);
    else {
        k = luaL_checknumber(l, 1);
        check_vector(l, 2, v);
    }
    push_vector(l, v[0] * k, v[1] * k, v[2] * k);
    return 1;
}

int vector_arith_unm(lua_State* l) {
    double v[3];
    check_vector(l, 1, v);
    push_vector(l, -v[0], -v[1], -v[2]);
    return 1;
}

int vector_eq(lua_State* l) {
    double a[3], b[3];
    lua_pushboolean(l, to_vector(l, 1, a) && to_vector(l, 2, b) && a[0] == b[0] && a[1] == b[1] && a[2] == b[2]);
    return 1;
}

int vector_tostring(lua_State* l) {
    double v[3];
    check_vector(l, 1, v);
    const auto text = "Vector(" + core::json5::number(v[0]) + ", " + core::json5::number(v[1]) + ", " + core::json5::number(v[2]) + ")";
    lua_pushlstring(l, text.data(), text.size());
    return 1;
}

int vector_new(lua_State* l) {
    push_vector(l, finite_argument(l, 1, "Vector.new"), finite_argument(l, 2, "Vector.new"), finite_argument(l, 3, "Vector.new"));
    return 1;
}

lua_CFunction vector_method(const int atom) {
    switch (atom) {
    case atom_length: return vector_length;
    case atom_distance: return vector_distance;
    case atom_distance_xyz: return vector_distance_xyz;
    case atom_unpack: return vector_unpack;
    case atom_offset: return vector_offset;
    case atom_add: return vector_add;
    case atom_to_local: return vector_to_local;
    default: return nullptr;
    }
}

// The userdata's: fields by atom, methods by __namecall.
int vector_index(lua_State* l) {
    const auto* v = static_cast<const VectorUserdata*>(lua_touserdatatagged(l, 1, tag_vector));
    if (!v) luaL_typeerror(l, 1, "Vector");
    std::size_t length = 0;
    int atom = atom_none;
    const char* key = lua_tolstringatom(l, 2, &length, &atom);
    if (!key) luaL_typeerror(l, 2, "string");
    switch (atom) {
    case atom_x: lua_pushnumber(l, v->x); return 1;
    case atom_y: lua_pushnumber(l, v->y); return 1;
    case atom_z: lua_pushnumber(l, v->z); return 1;
    default: break;
    }
    if (const auto method = vector_method(atom)) {
        lua_pushcfunction(l, method, key);
        return 1;
    }
    raise(l, trf("Vector has no member '%s'", key));
}

int vector_namecall(lua_State* l) {
    int atom = atom_none;
    const char* name = lua_namecallatom(l, &atom);
    if (const auto method = vector_method(atom)) return method(l);
    raise(l, trf("Vector has no method '%s'", name ? name : "?"));
}

int vector_newindex(lua_State* l) {
    raise(l, tr("a Vector cannot be changed: make a new one (Vector.new, Offset, +)"));
}

// --- Location ---------------------------------------------------------------

int location_new(lua_State* l) {
    push_location(l, static_cast<int>(check_whole(l, 1, "Location.new")), static_cast<int>(check_whole(l, 2, "Location.new")),
                  finite_argument(l, 3, "Location.new"), finite_argument(l, 4, "Location.new"), finite_argument(l, 5, "Location.new"));
    return 1;
}

int location_index(lua_State* l) {
    const auto* at = static_cast<const LocationUserdata*>(lua_touserdatatagged(l, 1, tag_location));
    if (!at) luaL_typeerror(l, 1, "Location");
    std::size_t length = 0;
    int atom = atom_none;
    const char* key = lua_tolstringatom(l, 2, &length, &atom);
    if (!key) luaL_typeerror(l, 2, "string");
    switch (atom) {
    case atom_tile_x: lua_pushnumber(l, at->tile_x); return 1;
    case atom_tile_z: lua_pushnumber(l, at->tile_z); return 1;
    case atom_x: lua_pushnumber(l, at->x); return 1;
    case atom_y: lua_pushnumber(l, at->y); return 1;
    case atom_z: lua_pushnumber(l, at->z); return 1;
    default: raise(l, trf("Location has no member '%s'", key));
    }
}

int location_newindex(lua_State* l) {
    raise(l, tr("a Location cannot be changed: make a new one (Location.new)"));
}

int location_eq(lua_State* l) {
    double a[5], b[5];
    lua_pushboolean(l, to_location(l, 1, a) && to_location(l, 2, b) && std::equal(a, a + 5, b));
    return 1;
}

int location_tostring(lua_State* l) {
    double at[5];
    if (!to_location(l, 1, at)) luaL_typeerror(l, 1, "Location");
    const auto text = "Location(" + core::json5::number(at[0]) + ", " + core::json5::number(at[1]) + ", " + core::json5::number(at[2]) + ", " +
                      core::json5::number(at[3]) + ", " + core::json5::number(at[4]) + ")";
    lua_pushlstring(l, text.data(), text.size());
    return 1;
}

void set(lua_State* l, const char* name, lua_CFunction function) {
    lua_pushcfunction(l, function, name);
    lua_setfield(l, -2, name);
}

// --- JSON5 --------------------------------------------------------------------

struct Encoder {
    lua_State* l;
    bool strict, indent;
    std::vector<const void*> open; // the tables being written: a cycle
    std::string out;

    void newline(const int depth) {
        if (!indent) return;
        out += '\n';
        out.append(static_cast<std::size_t>(depth) * 2, ' ');
    }

    void number(const double value) {
        if (std::isnan(value)) out += strict ? "null" : "NaN";
        else if (std::isinf(value)) out += strict ? "null" : value > 0 ? "Infinity" : "-Infinity";
        else out += core::json5::number(value);
    }

    void members(const std::vector<std::pair<std::string, double>>& list, const int depth) {
        out += '{';
        bool first = true;
        for (const auto& [name, value] : list) {
            out += first ? "" : ",";
            first = false;
            newline(depth + 1);
            out += core::json5::key(name, strict);
            out += indent ? ": " : ":";
            number(value);
        }
        newline(depth);
        out += '}';
    }

    void value(const int index, const int depth) {
        if (depth > 64) raise(l, tr("util.Json5.Encode: tables deeper than 64"));
        lua_checkstack(l, 4);
        double v[5];
        switch (lua_type(l, index)) {
        case LUA_TNIL: out += "null"; return;
        case LUA_TBOOLEAN: out += lua_toboolean(l, index) ? "true" : "false"; return;
        case LUA_TNUMBER: number(lua_tonumber(l, index)); return;
        case LUA_TSTRING: {
            std::size_t length = 0;
            const char* text = lua_tolstring(l, index, &length);
            out += core::json5::quote(std::string_view(text, length));
            return;
        }
        case LUA_TVECTOR: {
            const float* f = lua_tovector(l, index);
            out += '[';
            for (int i = 0; i < 3; ++i) {
                if (i) out += indent ? ", " : ",";
                number(f[i]);
            }
            out += ']';
            return;
        }
        default: break;
        }
        if (to_vector(l, index, v)) {
            members({{"X", v[0]}, {"Y", v[1]}, {"Z", v[2]}}, depth);
            return;
        }
        if (to_location(l, index, v)) {
            members({{"TileX", v[0]}, {"TileZ", v[1]}, {"X", v[2]}, {"Y", v[3]}, {"Z", v[4]}}, depth);
            return;
        }
        if (!lua_istable(l, index)) raise(l, trf("util.Json5.Encode: a %s cannot be written", luaL_typename(l, index)));
        table(index, depth);
    }

    void table(int index, const int depth) {
        if (index < 0) index = lua_gettop(l) + index + 1;
        const void* self = lua_topointer(l, index);
        if (std::find(open.begin(), open.end(), self) != open.end()) raise(l, tr("util.Json5.Encode: a table inside itself"));
        open.push_back(self);
        // An array: keys 1..n and nothing else; otherwise string keys.
        std::size_t count = 0;
        bool strings = true, whole = true;
        double highest = 0.0;
        lua_pushnil(l);
        while (lua_next(l, index)) {
            ++count;
            if (lua_type(l, -2) == LUA_TNUMBER) {
                const double key = lua_tonumber(l, -2);
                if (key >= 1.0 && std::floor(key) == key) highest = std::max(highest, key);
                else whole = false;
                strings = false;
            } else if (lua_type(l, -2) == LUA_TSTRING) {
                whole = false;
            } else {
                strings = whole = false;
            }
            lua_pop(l, 1);
        }
        if (count > 0 && whole && highest == static_cast<double>(count)) {
            out += '[';
            for (std::size_t i = 1; i <= count; ++i) {
                if (i > 1) out += ',';
                newline(depth + 1);
                lua_rawgeti(l, index, static_cast<int>(i));
                value(-1, depth + 1);
                lua_pop(l, 1);
            }
            newline(depth);
            out += ']';
        } else if (count == 0) {
            out += "[]";
        } else {
            if (!strings) raise(l, tr("util.Json5.Encode: a table's keys are texts, or 1..n with no gaps"));
            std::vector<std::string> keys;
            lua_pushnil(l);
            while (lua_next(l, index)) {
                std::size_t length = 0;
                const char* key = lua_tolstring(l, -2, &length);
                keys.emplace_back(key, length);
                lua_pop(l, 1);
            }
            std::sort(keys.begin(), keys.end());
            out += '{';
            bool first = true;
            for (const auto& key : keys) {
                out += first ? "" : ",";
                first = false;
                newline(depth + 1);
                out += core::json5::key(key, strict);
                out += indent ? ": " : ":";
                lua_pushlstring(l, key.data(), key.size());
                lua_rawget(l, index);
                value(-1, depth + 1);
                lua_pop(l, 1);
            }
            newline(depth);
            out += '}';
        }
        open.pop_back();
    }
};

} // namespace

void use_table_vectors(const bool on) noexcept {
    table_vectors_wanted = on;
}

std::int16_t atom_of(const char* text, const std::size_t length) noexcept {
    // Luau asks once per string, when an atom is first wanted: the length first.
    if (length == 0 || length > 11) return atom_none;
    for (std::size_t i = 0; i < std::size(atom_names); ++i) {
        if (atom_names[i].size() == length && std::memcmp(atom_names[i].data(), text, length) == 0) return static_cast<std::int16_t>(i);
    }
    return atom_none;
}

void push_vector(lua_State* l, const double x, const double y, const double z) {
    const auto& impl = impl_of(l);
    if (impl.table_vectors) {
        lua_createtable(l, 0, 3);
        lua_pushnumber(l, x);
        lua_setfield(l, -2, "X");
        lua_pushnumber(l, y);
        lua_setfield(l, -2, "Y");
        lua_pushnumber(l, z);
        lua_setfield(l, -2, "Z");
        lua_getref(l, impl.vector_meta);
        lua_setmetatable(l, -2);
        lua_setreadonly(l, -1, true);
        return;
    }
    auto* v = static_cast<VectorUserdata*>(lua_newuserdatataggedwithmetatable(l, sizeof(VectorUserdata), tag_vector));
    v->x = x;
    v->y = y;
    v->z = z;
}

bool to_vector(lua_State* l, const int index, double out[3]) {
    if (const auto* v = static_cast<const VectorUserdata*>(lua_touserdatatagged(l, index, tag_vector))) {
        out[0] = v->x;
        out[1] = v->y;
        out[2] = v->z;
        return true;
    }
    if (!lua_istable(l, index)) return false;
    const auto& impl = impl_of(l);
    if (!impl.table_vectors || !lua_getmetatable(l, index)) return false;
    lua_getref(l, impl.vector_meta);
    const bool ours = lua_rawequal(l, -1, -2) != 0;
    lua_pop(l, 2);
    if (!ours) return false;
    const int at = index < 0 ? lua_gettop(l) + index + 1 : index;
    lua_rawgetfield(l, at, "X");
    lua_rawgetfield(l, at, "Y");
    lua_rawgetfield(l, at, "Z");
    out[0] = lua_tonumber(l, -3);
    out[1] = lua_tonumber(l, -2);
    out[2] = lua_tonumber(l, -1);
    lua_pop(l, 3);
    return true;
}

void push_location(lua_State* l, const int tile_x, const int tile_z, const double x, const double y, const double z) {
    auto* at = static_cast<LocationUserdata*>(lua_newuserdatataggedwithmetatable(l, sizeof(LocationUserdata), tag_location));
    *at = {static_cast<double>(tile_x), static_cast<double>(tile_z), x, y, z};
}

bool to_location(lua_State* l, const int index, double out[5]) {
    const auto* at = static_cast<const LocationUserdata*>(lua_touserdatatagged(l, index, tag_location));
    if (!at) return false;
    out[0] = at->tile_x;
    out[1] = at->tile_z;
    out[2] = at->x;
    out[3] = at->y;
    out[4] = at->z;
    return true;
}

std::string encode_json5(lua_State* l, const int index, const bool strict, const bool indent) {
    Encoder encoder{.l = l, .strict = strict, .indent = indent};
    encoder.value(index < 0 ? lua_gettop(l) + index + 1 : index, 0);
    return std::move(encoder.out);
}

core::json5::Value value_json5(lua_State* l, const int index) {
    const auto text = encode_json5(l, index, true, false);
    auto parsed = core::json5::parse(text);
    return parsed.ok() ? std::move(*parsed.value) : core::json5::Value{};
}

void push_json5(lua_State* l, const core::json5::Value& value) {
    lua_checkstack(l, 4);
    switch (value.kind) {
    case core::json5::Kind::null: lua_pushnil(l); return;
    case core::json5::Kind::boolean: lua_pushboolean(l, value.boolean); return;
    case core::json5::Kind::number: lua_pushnumber(l, value.number); return;
    case core::json5::Kind::string: lua_pushlstring(l, value.string.data(), value.string.size()); return;
    case core::json5::Kind::array: {
        lua_createtable(l, static_cast<int>(value.items.size()), 0);
        int n = 0;
        for (const auto& item : value.items) {
            push_json5(l, item);
            lua_rawseti(l, -2, ++n);
        }
        return;
    }
    case core::json5::Kind::object:
        lua_createtable(l, 0, static_cast<int>(value.members.size()));
        for (const auto& [key, member] : value.members) {
            lua_pushlstring(l, key.data(), key.size());
            push_json5(l, member);
            lua_rawset(l, -3);
        }
        return;
    }
}

void open_values(lua_State* l) {
    auto& impl = impl_of(l);
    impl.table_vectors = table_vectors_wanted;
    // The userdata Vector's metatable.
    lua_createtable(l, 0, 12);
    set(l, "__index", vector_index);
    set(l, "__namecall", vector_namecall);
    set(l, "__newindex", vector_newindex);
    set(l, "__add", vector_arith_add);
    set(l, "__sub", vector_arith_sub);
    set(l, "__mul", vector_arith_mul);
    set(l, "__unm", vector_arith_unm);
    set(l, "__eq", vector_eq);
    set(l, "__tostring", vector_tostring);
    lua_pushstring(l, "Vector");
    lua_setfield(l, -2, "__type");
    lua_pushstring(l, "locked");
    lua_setfield(l, -2, "__metatable");
    lua_setreadonly(l, -1, true);
    lua_setuserdatametatable(l, tag_vector);
    // The table Vector's (the bench's): methods found in __index's table.
    lua_createtable(l, 0, 10);
    lua_createtable(l, 0, 8);
    set(l, "Length", vector_length);
    set(l, "Distance", vector_distance);
    set(l, "DistanceXYZ", vector_distance_xyz);
    set(l, "Unpack", vector_unpack);
    set(l, "Offset", vector_offset);
    set(l, "Add", vector_add);
    set(l, "ToLocal", vector_to_local);
    lua_setreadonly(l, -1, true);
    lua_setfield(l, -2, "__index");
    set(l, "__add", vector_arith_add);
    set(l, "__sub", vector_arith_sub);
    set(l, "__mul", vector_arith_mul);
    set(l, "__unm", vector_arith_unm);
    set(l, "__eq", vector_eq);
    set(l, "__tostring", vector_tostring);
    lua_pushstring(l, "Vector");
    lua_setfield(l, -2, "__type");
    lua_pushstring(l, "locked");
    lua_setfield(l, -2, "__metatable");
    lua_setreadonly(l, -1, true);
    impl.vector_meta = lua_ref(l, -1);
    lua_pop(l, 1);
    // Location's.
    lua_createtable(l, 0, 6);
    set(l, "__index", location_index);
    set(l, "__newindex", location_newindex);
    set(l, "__eq", location_eq);
    set(l, "__tostring", location_tostring);
    lua_pushstring(l, "Location");
    lua_setfield(l, -2, "__type");
    lua_pushstring(l, "locked");
    lua_setfield(l, -2, "__metatable");
    lua_setreadonly(l, -1, true);
    lua_setuserdatametatable(l, tag_location);
    // The globals Vector and Location.
    lua_createtable(l, 0, 2);
    set(l, "new", vector_new);
    push_vector(l, 0.0, 0.0, 0.0);
    lua_setfield(l, -2, "Zero");
    lua_setreadonly(l, -1, true);
    lua_setglobal(l, "Vector");
    lua_createtable(l, 0, 1);
    set(l, "new", location_new);
    lua_setreadonly(l, -1, true);
    lua_setglobal(l, "Location");
}

} // namespace openrts::mods
