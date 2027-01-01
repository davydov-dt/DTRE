// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Handles (docs/mods-api.md §4.2): one userdata per thing by its lasting
// id; h.X finds (1) the methods, (2) the engine's members (Id, the
// described events), (3) the declared fields by the reflection, (4) the
// mod's own table of the handle. A field written on the server is a command
// applied in phase 1; on a client a field of the server's state is an
// error. h:Name(...) finds the described methods (reflect::Method) of the
// kind, then of the thing's type: called by values or as the host bound
// them, their side checked; one that changes the state is a command as a
// field's write is. Then the kind's own.

#include "host_internal.hpp"

#include <cmath>

#include <openrts/ui/text.hpp>

namespace openrts::mods {

using ui::tr;
using ui::trf;

namespace {

[[noreturn]] void raise(lua_State* l, const std::string& message) {
    luaL_error(l, "%s", message.c_str());
}

struct Found {
    HandleUserdata* handle;
    const HandleKind* kind;
    void* object;
};

// The handle at 1 and its thing, or the error "the object is deleted".
Found check(lua_State* l) {
    auto* h = to_handle(l, 1);
    if (!h) luaL_typeerror(l, 1, "handle");
    const auto& impl = impl_of(l);
    const auto& kind = impl.kinds.at(static_cast<std::size_t>(h->kind));
    void* object = kind.find(h->id);
    if (!object) raise(l, trf("%s %llu: the object is deleted", kind.name.c_str(), static_cast<unsigned long long>(h->id)));
    return {h, &kind, object};
}

// The mod's own table of the handle at 1 (made when `make`), pushed; false: none.
bool push_own_table(lua_State* l, const HandleUserdata& h, const bool make) {
    auto& impl = impl_of(l);
    Mod* mod = impl.mod_of(l);
    if (!mod) raise(l, tr("a handle's own table belongs to a mod: used outside one"));
    lua_getref(l, mod->own_tables);
    lua_rawgeti(l, -1, h.kind + 1);
    if (lua_isnil(l, -1)) {
        lua_pop(l, 1);
        if (!make) {
            lua_pop(l, 1);
            return false;
        }
        lua_newtable(l);
        lua_pushvalue(l, -1);
        lua_rawseti(l, -3, h.kind + 1);
    }
    lua_pushnumber(l, static_cast<double>(h.id));
    lua_rawget(l, -2);
    if (lua_isnil(l, -1)) {
        lua_pop(l, 1);
        if (!make) {
            lua_pop(l, 2);
            return false;
        }
        lua_newtable(l);
        lua_pushnumber(l, static_cast<double>(h.id));
        lua_pushvalue(l, -2);
        lua_rawset(l, -4);
    }
    lua_replace(l, -3);
    lua_pop(l, 1);
    return true;
}

int handle_get_table(lua_State* l) {
    const auto found = check(l);
    push_own_table(l, *found.handle, true);
    return 1;
}

const reflect::Member* field_of(lua_State* l, const Found& found, const std::string_view key) {
    const auto* type = found.kind->type ? found.kind->type(found.handle->id) : nullptr;
    return type ? impl_of(l).field(*type, key) : nullptr;
}

std::string owner_name(const Found& found) {
    const auto* type = found.kind->type ? found.kind->type(found.handle->id) : nullptr;
    return type ? type->name : found.kind->name;
}

// What the description has under `key` for the handle: its kind's
// (HandleKind::described), then its own type's (`type`). `owner` gets the
// type that had it.
template <typename Entry>
const Entry* described_of(lua_State* l, const Found& found, const reflect::TypeInfo* type, const std::string_view key,
                          std::unordered_map<std::string_view, Entry> ModHost::Impl::TypeIndex::*where,
                          bool (*any)(const reflect::TypeInfo&), const reflect::TypeInfo** owner = nullptr) {
    auto& impl = impl_of(l);
    const auto look = [&](const reflect::TypeInfo* type) -> const Entry* {
        if (!type || !any(*type)) return nullptr;
        const auto& names = impl.index_of(*type).*where;
        const auto it = names.find(key);
        if (it == names.end()) return nullptr;
        if (owner) *owner = type;
        return &it->second;
    };
    if (const auto* entry = look(found.kind->described)) return entry;
    return type != found.kind->described ? look(type) : nullptr;
}

bool has_methods(const reflect::TypeInfo& type) { return !type.methods.empty(); }
bool has_events(const reflect::TypeInfo& type) { return !type.events.empty(); }

// A described method called: its side, then as the host bound it or by
// values (read: at once; a command: as a field's write).
int call_described(lua_State* l, const Found& found, const ModHost::Impl::MethodEntry& entry, const reflect::TypeInfo& type) {
    auto& impl = impl_of(l);
    const auto& method = *entry.method;
    const auto& kind = *found.kind;
    const std::string label = type.name + ":" + entry.name;
    if (method.side == reflect::Side::server && impl.side == Side::client)
        raise(l, trf("%s is the server's: ask the server through net", label.c_str()));
    if (method.side == reflect::Side::client && impl.side == Side::server) raise(l, trf("%s is the players' (client/)", label.c_str()));
    if (entry.bound) return entry.bound(l, found.handle->id);
    if (!method.call) raise(l, trf("%s is described and not built yet in this openRTS", label.c_str()));
    const int given = lua_gettop(l) - 1;
    const int most = static_cast<int>(entry.parameters.size());
    if (given > most) raise(l, trf("%s: %d arguments at most, %d given", label.c_str(), most, given));
    std::vector<reflect::Value> arguments;
    arguments.reserve(static_cast<std::size_t>(given));
    for (int k = 0; k < given; ++k) arguments.push_back(field_value(l, 2 + k, entry.parameters[static_cast<std::size_t>(k)], label));
    for (int k = given; k < most; ++k) {
        const auto& parameter = entry.parameters[static_cast<std::size_t>(k)];
        if (!parameter.type.optional) raise(l, trf("%s: argument %d (%s) is missing", label.c_str(), k + 1, pascal_case(parameter.name).c_str()));
    }
    if (method.phase == reflect::Phase::read) {
        reflect::Value result;
        if (!method.call(found.object, arguments, result)) raise(l, trf("%s: the arguments do not fit", label.c_str()));
        if (!method.returns) return 0;
        push_value(l, entry.result, result, label);
        return 1;
    }
    // It changes the state: the rules of a field's write.
    const bool own = kind.own && kind.own(found.handle->id);
    if (kind.server_state && !own && impl.side == Side::client)
        raise(l, trf("%s is the server's: ask the server through net", label.c_str()));
    Mod* mod = impl.mod_of(l);
    if (!mod) raise(l, tr("a handle's method called outside a mod"));
    const bool at_once = !kind.server_state || own;
    if (!at_once && !mod->source.manifest.has(kind.permission) && !(kind.mine && kind.mine(found.handle->id, mod->id())))
        raise(l, trf("the mod has no permission '%s' (mod.json5)", to_string(kind.permission)));
    Command command{.phase = 1, .kind = "method.call", .target = kind.name + " " + std::to_string(found.handle->id) + " " + method.name, .label = label};
    CommandRecord extra;
    extra.handle_kind = found.handle->kind;
    extra.handle_id = found.handle->id;
    extra.method = &method;
    extra.arguments = std::move(arguments);
    extra.keep_all = method.policy != reflect::Policy::replace;
    impl.push_command(l, *mod, std::move(command), std::move(extra));
    // A side's own thing: done at once, the command says how it went.
    if (at_once) {
        if (auto& record = impl.commands.back(); !record.decided) impl.decide(record, call_method(kind, found.object, record));
    }
    return 1;
}

int handle_index(lua_State* l) {
    const auto found = check(l);
    std::size_t length = 0;
    int atom = atom_none;
    const char* key = lua_tolstringatom(l, 2, &length, &atom);
    if (!key) luaL_typeerror(l, 2, "string");
    switch (atom) {
    case atom_get_table: lua_pushcfunction(l, handle_get_table, "GetTable"); return 1;
    case atom_id: lua_pushnumber(l, static_cast<double>(found.handle->id)); return 1;
    default: break;
    }
    const auto* type = found.kind->type ? found.kind->type(found.handle->id) : nullptr;
    // A described event (h.Changed): the thing's own, made when first asked for.
    if (const auto* const* event =
            described_of<const reflect::Event*>(l, found, type, std::string_view(key, length), &ModHost::Impl::TypeIndex::events, has_events)) {
        auto& impl = impl_of(l);
        const Mod* mod = impl.mod_of(l);
        impl.push_event(l, impl.described_event(found.handle->kind, found.handle->id, **event, true), mod ? mod->key : 0);
        return 1;
    }
    // The kind's own members (stage 2's trains, switches ...).
    if (found.kind->get) {
        if (const int n = found.kind->get(l, found.handle->id, std::string_view(key, length)); n > 0) return n;
    }
    if (const auto* member = type ? impl_of(l).field(*type, std::string_view(key, length)) : nullptr) {
        const auto value = member->get(found.object);
        if (std::holds_alternative<std::monostate>(value) &&
            (member->type.kind == reflect::Kind::list || member->type.kind == reflect::Kind::structure))
            push_value(l, *member, value, owner_name(found)); // its error
        push_value(l, *member, value, {});
        return 1;
    }
    if (!push_own_table(l, *found.handle, false)) {
        lua_pushnil(l);
        return 1;
    }
    lua_pushvalue(l, 2);
    lua_rawget(l, -2);
    return 1;
}

int handle_namecall(lua_State* l) {
    int atom = atom_none;
    const char* name = lua_namecallatom(l, &atom);
    if (atom == atom_get_table) return handle_get_table(l);
    const auto found = check(l);
    if (name) {
        const reflect::TypeInfo* owner = nullptr;
        const auto* type = found.kind->type ? found.kind->type(found.handle->id) : nullptr;
        if (const auto* entry = described_of<ModHost::Impl::MethodEntry>(l, found, type, name, &ModHost::Impl::TypeIndex::methods, has_methods, &owner))
            return call_described(l, found, *entry, *owner);
    }
    if (found.kind->call && name) {
        if (const int n = found.kind->call(l, found.handle->id, name); n >= 0) return n;
    }
    raise(l, trf("%s has no method '%s'", found.kind->name.c_str(), name ? name : "?"));
}

int handle_newindex(lua_State* l) {
    auto& impl = impl_of(l);
    const auto found = check(l);
    std::size_t length = 0;
    const char* key = luaL_checklstring(l, 2, &length);
    const std::string_view name(key, length);
    const int atom = atom_of(key, length);
    if (atom == atom_id || atom == atom_get_table) raise(l, trf("%s.%s cannot be written", found.kind->name.c_str(), key));
    // A member of its own the kind takes (a document's Visible).
    if (found.kind->set && found.kind->set(l, found.handle->id, name)) return 0;
    // The kind's own members are read only: changed by its commands.
    if (found.kind->get && found.kind->get(l, found.handle->id, name) > 0)
        raise(l, trf("%s.%s is read only: changed by its commands", found.kind->name.c_str(), key));
    const auto* member = field_of(l, found, name);
    if (!member) {
        // Not a field: the mod's own table of the handle.
        push_own_table(l, *found.handle, true);
        lua_pushvalue(l, 2);
        lua_pushvalue(l, 3);
        lua_rawset(l, -3);
        return 0;
    }
    const auto owner = owner_name(found);
    if (member->read_only) raise(l, trf("%s.%s is read only", owner.c_str(), key));
    auto value = field_value(l, 3, *member, owner);
    // The side's own thing of a server's kind (a player's view object): written at once.
    const bool own = found.kind->own && found.kind->own(found.handle->id);
    if (found.kind->server_state && !own && impl.side == Side::client)
        raise(l, trf("%s.%s is the server's: ask the server through net", owner.c_str(), key));
    if (!found.kind->server_state || own) {
        const auto old = found.kind->changed ? member->get(found.object) : reflect::Value{};
        if (!member->set(found.object, value)) raise(l, trf("%s.%s: the value does not fit", owner.c_str(), key));
        if (found.kind->changed) found.kind->changed(found.handle->id, *member, old);
        return 0;
    }
    // The server: a command in phase 1, the one written last this tick wins.
    Mod* mod = impl.mod_of(l);
    if (!mod) raise(l, tr("a handle's field written outside a mod"));
    if (!mod->source.manifest.has(found.kind->permission) && !(found.kind->mine && found.kind->mine(found.handle->id, mod->id())))
        raise(l, trf("the mod has no permission '%s' (mod.json5)", to_string(found.kind->permission)));
    Command command{.phase = 1,
                    .kind = "field.set",
                    .target = found.kind->name + " " + std::to_string(found.handle->id) + " " + member->name,
                    .label = owner + "." + std::string(name)};
    if (found.kind->version) command.version = found.kind->version(found.handle->id, *member);
    CommandRecord extra;
    extra.handle_kind = found.handle->kind;
    extra.handle_id = found.handle->id;
    extra.member = member;
    extra.value = std::move(value);
    impl.push_command(l, *mod, std::move(command), std::move(extra));
    lua_pop(l, 1); // a field's write gives no command back: its FieldChanged tells (stage 4)
    return 0;
}

int handle_tostring(lua_State* l) {
    auto* h = to_handle(l, 1);
    if (!h) luaL_typeerror(l, 1, "handle");
    const auto& kind = impl_of(l).kinds.at(static_cast<std::size_t>(h->kind));
    auto text = kind.name + " " + std::to_string(h->id);
    if (!kind.find(h->id)) text += tr(" (deleted)");
    lua_pushlstring(l, text.data(), text.size());
    return 1;
}

const char* kind_word(const reflect::Kind kind) {
    switch (kind) {
    case reflect::Kind::boolean: return "true or false";
    case reflect::Kind::integer: return "a whole number";
    case reflect::Kind::real: return "a number";
    case reflect::Kind::text: return "a text";
    case reflect::Kind::asset: return "a file's path";
    case reflect::Kind::object: return "an object's id";
    default: return "a value";
    }
}

void check_range(lua_State* l, const double value, const reflect::Member& member, const std::string& owner) {
    const auto field = pascal_case(member.name);
    if ((member.meta.min && value < *member.meta.min) || (member.meta.max && value > *member.meta.max)) {
        if (member.meta.min && member.meta.max)
            raise(l, trf("%s.%s: from %g to %g expected, %g given", owner.c_str(), field.c_str(), *member.meta.min, *member.meta.max, value));
        if (member.meta.min) raise(l, trf("%s.%s: %g or more expected, %g given", owner.c_str(), field.c_str(), *member.meta.min, value));
        raise(l, trf("%s.%s: %g or less expected, %g given", owner.c_str(), field.c_str(), *member.meta.max, value));
    }
}

} // namespace

ModHost::Impl::TypeIndex& ModHost::Impl::index_of(const reflect::TypeInfo& type) {
    auto [it, made] = type_index.try_emplace(&type);
    auto& index = it->second;
    if (!made) return index;
    for (const auto& member : type.members) {
        if (member.meta.internal) continue; // the engine's own: never Luau's (§4.2)
        const auto& name = index.names.emplace_back(pascal_case(member.name));
        index.by_name.emplace(name, &member);
    }
    for (const auto& method : type.methods) {
        const auto& name = index.names.emplace_back(pascal_case(method.name));
        auto& entry = index.methods[name];
        entry.method = &method;
        entry.name = name;
        for (const auto& parameter : method.parameters) {
            auto& member = entry.parameters.emplace_back();
            member.name = parameter.name;
            member.type = parameter.type;
        }
        entry.result.name = "result";
        entry.result.type = method.result;
    }
    for (const auto& event : type.events) index.events.emplace(index.names.emplace_back(pascal_case(event.name)), &event);
    return index;
}

const reflect::Member* ModHost::Impl::field(const reflect::TypeInfo& type, const std::string_view key) {
    const auto& index = index_of(type);
    const auto found = index.by_name.find(key);
    return found == index.by_name.end() ? nullptr : found->second;
}

std::uint64_t ModHost::Impl::described_event(const int kind, const std::uint64_t id, const reflect::Event& event, const bool make) {
    const auto key = std::tuple{kind, id, &event};
    if (const auto it = described_events.find(key); it != described_events.end()) return it->second;
    if (!make) return 0;
    EventSide who = EventSide::both;
    if (event.side == reflect::Side::server) who = EventSide::server;
    if (event.side == reflect::Side::client) who = EventSide::client;
    const auto made = new_event(kinds.at(static_cast<std::size_t>(kind)).name + "." + pascal_case(event.name), who);
    described_events.emplace(key, made);
    return made;
}

void ModHost::Impl::fire_described(const int kind, const std::uint64_t id, const reflect::Event* event, const std::function<int(lua_State*)>& push) {
    if (!event || described_events.empty()) return;
    if (const auto made = described_event(kind, id, *event, false)) fire(made, push);
}

bool ModHost::bind_method(const reflect::TypeInfo& type, const std::string_view name, std::function<int(lua_State*, std::uint64_t)> call) {
    auto& methods = impl_->index_of(type).methods;
    const auto key = pascal_case(name);
    const auto it = methods.find(key);
    if (it == methods.end()) return false;
    it->second.bound = std::move(call);
    return true;
}

void ModHost::fire_event(const int kind, const std::uint64_t id, const std::string_view event, const std::function<int(lua_State*)>& push) {
    auto& i = *impl_;
    if (kind < 0 || static_cast<std::size_t>(kind) >= i.kinds.size()) return;
    const auto& k = i.kinds[static_cast<std::size_t>(kind)];
    const reflect::Event* found = k.described ? k.described->find_event(event) : nullptr;
    if (!found && k.type) {
        if (const auto* type = k.type(id)) found = type->find_event(event);
    }
    i.fire_described(kind, id, found, push);
}

Outcome call_method(const HandleKind& kind, void* object, const CommandRecord& record) {
    const auto& method = *record.method;
    const std::string label = tr(record.command.label.c_str());
    reflect::Value result;
    if (!method.call(object, record.arguments, result))
        return Outcome{.ok = false, .refusal = Refusal::rule, .reason = trf("%s: the arguments do not fit", label.c_str())};
    // One that answers false was refused by its owner's rules.
    if (const auto* done = std::get_if<bool>(&result); done && !*done)
        return Outcome{.ok = false, .refusal = Refusal::rule, .reason = trf("%s: refused by its owner's rules", label.c_str())};
    if (kind.called) kind.called(record.handle_id, method);
    return {};
}

HandleUserdata* to_handle(lua_State* l, const int index) {
    const int tag = lua_userdatatag(l, index);
    if (tag < tag_handle_first || tag > tag_handle_last) return nullptr;
    return static_cast<HandleUserdata*>(lua_touserdatatagged(l, index, tag));
}

void push_value(lua_State* l, const reflect::Member& member, const reflect::Value& value, const std::string& owner) {
    if (std::holds_alternative<std::monostate>(value)) {
        if (member.type.kind == reflect::Kind::list || member.type.kind == reflect::Kind::structure)
            raise(l, trf("%s.%s: lists and structures are read through the API of stage 4", owner.c_str(), pascal_case(member.name).c_str()));
        lua_pushnil(l);
    } else if (const auto* b = std::get_if<bool>(&value)) {
        lua_pushboolean(l, *b);
    } else if (const auto* i = std::get_if<std::int64_t>(&value)) {
        lua_pushnumber(l, static_cast<double>(*i));
    } else if (const auto* d = std::get_if<double>(&value)) {
        lua_pushnumber(l, *d);
    } else if (const auto* s = std::get_if<std::string>(&value)) {
        lua_pushlstring(l, s->data(), s->size());
    } else if (const auto* v = std::get_if<reflect::Vector>(&value)) {
        if (member.type.arity == 3 && !member.type.quaternion && member.type.scalar == reflect::Scalar::f64) {
            // A position in doubles (a Transform's, a class's Vector field): a Vector (§4.3).
            push_vector(l, (*v)[0], (*v)[1], (*v)[2]);
        } else if (member.type.arity <= 3 && !member.type.quaternion) {
            lua_pushvector(l, static_cast<float>((*v)[0]), static_cast<float>((*v)[1]), member.type.arity > 2 ? static_cast<float>((*v)[2]) : 0.0f);
        } else {
            lua_createtable(l, 0, 4);
            const char* names[] = {"X", "Y", "Z", "W"};
            for (int k = 0; k < 4; ++k) {
                lua_pushnumber(l, (*v)[static_cast<std::size_t>(k)]);
                lua_setfield(l, -2, names[k]);
            }
            lua_setreadonly(l, -1, true);
        }
    }
}

reflect::Value field_value(lua_State* l, const int index, const reflect::Member& member, const std::string& owner) {
    const auto field = pascal_case(member.name);
    const auto& type = member.type;
    const auto wrong = [&](const char* expected) {
        raise(l, trf("%s.%s: %s expected, %s given", owner.c_str(), field.c_str(), tr(expected), luaL_typename(l, index)));
    };
    if (lua_isnil(l, index)) {
        if (type.optional || type.kind == reflect::Kind::object) return std::monostate{};
        wrong(kind_word(type.kind));
    }
    switch (type.kind) {
    case reflect::Kind::boolean:
        if (!lua_isboolean(l, index)) wrong(kind_word(type.kind));
        return lua_toboolean(l, index) != 0;
    case reflect::Kind::integer:
    case reflect::Kind::real:
    case reflect::Kind::object: {
        if (type.kind == reflect::Kind::object) {
            if (const auto* h = to_handle(l, index)) return static_cast<std::int64_t>(h->id);
        }
        if (lua_type(l, index) != LUA_TNUMBER) wrong(kind_word(type.kind));
        const double number = lua_tonumber(l, index);
        if (!std::isfinite(number)) raise(l, trf("%s.%s: a finite number expected", owner.c_str(), field.c_str()));
        if (type.kind != reflect::Kind::real && std::floor(number) != number) raise(l, trf("%s.%s: a whole number expected, %g given", owner.c_str(), field.c_str(), number));
        check_range(l, number, member, owner);
        if (type.kind == reflect::Kind::real) return number;
        return static_cast<std::int64_t>(number);
    }
    case reflect::Kind::text:
    case reflect::Kind::asset:
        if (lua_type(l, index) != LUA_TSTRING) wrong(kind_word(type.kind));
        return std::string(lua_tostring(l, index));
    case reflect::Kind::choice: {
        std::string names;
        for (const auto& [_, name] : type.choices) names += (names.empty() ? "" : ", ") + name;
        if (lua_type(l, index) == LUA_TSTRING) {
            const std::string given = lua_tostring(l, index);
            for (const auto& [_, name] : type.choices) {
                if (name == given) return given;
            }
            raise(l, trf("%s.%s: one of %s expected, \"%s\" given", owner.c_str(), field.c_str(), names.c_str(), given.c_str()));
        }
        raise(l, trf("%s.%s: one of %s expected", owner.c_str(), field.c_str(), names.c_str()));
    }
    case reflect::Kind::vector: {
        reflect::Vector out{};
        double position[3]{};
        if (type.arity == 3 && !type.quaternion && to_vector(l, index, position)) {
            out = {position[0], position[1], position[2], 0.0};
        } else if (const float* f = lua_tovector(l, index)) {
            if (type.arity > 3 || type.quaternion) raise(l, trf("%s.%s: a table { X, Y, Z, W } expected", owner.c_str(), field.c_str()));
            out = {f[0], f[1], f[2], 0.0};
        } else if (lua_istable(l, index)) {
            const char* names[] = {"X", "Y", "Z", "W"};
            for (std::size_t k = 0; k < type.arity; ++k) {
                lua_getfield(l, index, names[k]);
                if (lua_type(l, -1) != LUA_TNUMBER) raise(l, trf("%s.%s: %s, a number, expected", owner.c_str(), field.c_str(), names[k]));
                out[k] = lua_tonumber(l, -1);
                lua_pop(l, 1);
            }
        } else {
            wrong(type.arity <= 3 && !type.quaternion ? "a vector" : "a table { X, Y, Z, W }");
        }
        for (std::size_t k = 0; k < type.arity; ++k) {
            if (!std::isfinite(out[k])) raise(l, trf("%s.%s: finite numbers expected", owner.c_str(), field.c_str()));
            check_range(l, out[k], member, owner);
        }
        return out;
    }
    case reflect::Kind::list:
    case reflect::Kind::structure:
        raise(l, trf("%s.%s: lists and structures are written through the API of stage 4", owner.c_str(), field.c_str()));
    }
    return std::monostate{};
}

void open_handles(lua_State* l, ModHost::Impl& impl, const int kind) {
    const auto& k = impl.kinds.at(static_cast<std::size_t>(kind));
    lua_createtable(l, 0, 7);
    lua_pushcfunction(l, handle_index, "__index");
    lua_setfield(l, -2, "__index");
    lua_pushcfunction(l, handle_newindex, "__newindex");
    lua_setfield(l, -2, "__newindex");
    lua_pushcfunction(l, handle_namecall, "__namecall");
    lua_setfield(l, -2, "__namecall");
    lua_pushcfunction(l, handle_tostring, "__tostring");
    lua_setfield(l, -2, "__tostring");
    lua_pushlstring(l, k.name.data(), k.name.size());
    lua_setfield(l, -2, "__type");
    lua_pushstring(l, "locked");
    lua_setfield(l, -2, "__metatable");
    lua_setreadonly(l, -1, true);
    lua_setuserdatametatable(l, tag_handle_first + kind);
    // Its handles by id, held weakly: one per thing while anything holds it.
    lua_newtable(l);
    lua_createtable(l, 0, 1);
    lua_pushstring(l, "v");
    lua_setfield(l, -2, "__mode");
    lua_setmetatable(l, -2);
    impl.handle_cache.push_back(lua_ref(l, -1));
    lua_pop(l, 1);
}

void ModHost::push_handle(lua_State* l, const int kind, const std::uint64_t id) {
    auto& i = *impl_;
    lua_getref(l, i.handle_cache.at(static_cast<std::size_t>(kind)));
    lua_pushnumber(l, static_cast<double>(id));
    lua_rawget(l, -2);
    if (!lua_isnil(l, -1)) {
        lua_remove(l, -2);
        return;
    }
    lua_pop(l, 1);
    auto* h = static_cast<HandleUserdata*>(lua_newuserdatataggedwithmetatable(l, sizeof(HandleUserdata), tag_handle_first + kind));
    h->kind = kind;
    h->id = id;
    lua_pushnumber(l, static_cast<double>(id));
    lua_pushvalue(l, -2);
    lua_rawset(l, -4);
    lua_remove(l, -2);
}

void forget_handle(ModHost::Impl& impl, const int kind, const std::uint64_t id) {
    lua_State* l = impl.main;
    if (kind < 0 || static_cast<std::size_t>(kind) >= impl.handle_cache.size()) return;
    lua_getref(l, impl.handle_cache[static_cast<std::size_t>(kind)]);
    lua_pushnumber(l, static_cast<double>(id));
    lua_pushnil(l);
    lua_rawset(l, -3);
    lua_pop(l, 1);
    // Its described events go with it.
    for (auto it = impl.described_events.lower_bound(std::tuple{kind, id, static_cast<const reflect::Event*>(nullptr)});
         it != impl.described_events.end() && std::get<0>(it->first) == kind && std::get<1>(it->first) == id;) {
        impl.drop_event(it->second);
        it = impl.described_events.erase(it);
    }
    for (const auto& mod : impl.mods) {
        if (mod->own_tables == LUA_NOREF) continue;
        lua_getref(l, mod->own_tables);
        lua_rawgeti(l, -1, kind + 1);
        if (lua_istable(l, -1)) {
            lua_pushnumber(l, static_cast<double>(id));
            lua_pushnil(l);
            lua_rawset(l, -3);
        }
        lua_pop(l, 2);
    }
}

void ModHost::forget(const int kind, const std::uint64_t id) {
    forget_handle(*impl_, kind, id);
}

} // namespace openrts::mods
