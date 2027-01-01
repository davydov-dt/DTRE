// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// @openrts/anim (docs/mods-api.md §1.21): a world object whose model has
// bones, moved by an animation graph (docs/animation.md) at this player. The
// graph is played by the game; the mod sets its parameters, pulls its
// triggers, hears its clips' events and reads its states here, as the game
// told them after the last frame (ModHost::animations_said).

#include "host_internal.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

#include <openrts/core/virtual_path.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::mods {

using ui::tr;
using ui::trf;

struct AnimState {
    int animator = -1; // the handles' kind
    struct Animator {
        std::size_t mod{};      // whose it is
        std::uint64_t object{};
        DrawnAnimation asked;   // its values and triggers as the mods set them
        std::shared_ptr<const DrawnAnimation> given; // the same for the game, until they change
        AnimationNews news;
        std::map<std::string, std::uint64_t> handlers; // On's events by name
    };
    std::map<std::uint64_t, Animator> animators;     // by handle id
    std::map<std::uint64_t, std::uint64_t> by_object;
    std::vector<AnimationNews> said;                 // not yet told the mods
};

namespace {

// More events than this of one between two frames are not worth hearing.
constexpr std::size_t most_events = 64;
constexpr std::size_t most_values = 256;

AnimState& as_of(ModHost::Impl& impl) { return *impl.anim_state; }

[[noreturn]] void raise(lua_State* l, const std::string& message) { luaL_error(l, "%s", message.c_str()); }

Mod& running(lua_State* l, const char* what) {
    auto& impl = impl_of(l);
    auto* mod = impl.mod_of(l);
    if (!mod) raise(l, trf("%s: called outside a mod", what));
    return *mod;
}

AnimState::Animator* animator_of(ModHost::Impl& impl, const std::uint64_t id) {
    auto& all = as_of(impl).animators;
    const auto it = all.find(id);
    return it == all.end() ? nullptr : &it->second;
}

const AnimationNews::Parameter* parameter_of(const AnimState::Animator& a, const std::string_view name) {
    if (!a.news.about) return nullptr;
    for (const auto& p : a.news.about->parameters)
        if (p.name == name) return &p;
    return nullptr;
}

const char* type_name(const AnimationNews::Parameter::Type type) {
    using Type = AnimationNews::Parameter::Type;
    return type == Type::trigger ? "trigger" : type == Type::boolean ? "bool" : type == Type::integer ? "int" : "float";
}

// A name the graph has; before the graph is known any will do.
std::string named(lua_State* l, const AnimState::Animator& a, const char* what, const bool trigger) {
    std::size_t length = 0;
    const char* text = luaL_checklstring(l, 2, &length);
    std::string name(text, length);
    if (name.empty() || name.size() > 128) raise(l, trf("%s: a name (at most 128 bytes) expected", what));
    if (a.news.about) {
        const auto* p = parameter_of(a, name);
        const bool is = p && p->type == AnimationNews::Parameter::Type::trigger;
        if (!p || is != trigger) {
            std::string all;
            for (const auto& q : a.news.about->parameters)
                if ((q.type == AnimationNews::Parameter::Type::trigger) == trigger) all += (all.empty() ? "" : ", ") + q.name;
            raise(l, trigger ? trf("%s: the graph has no trigger '%s' (it has: %s)", what, name.c_str(), all.empty() ? "-" : all.c_str())
                             : trf("%s: the graph has no parameter '%s' (it has: %s)", what, name.c_str(), all.empty() ? "-" : all.c_str()));
        }
    }
    return name;
}

int animator_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    const auto* a = animator_of(impl, id);
    if (!a) return 0;
    if (key == "Ready") {
        lua_pushboolean(l, a->news.ready);
    } else if (key == "Error") {
        if (a->news.error.empty()) lua_pushnil(l);
        else lua_pushlstring(l, a->news.error.data(), a->news.error.size());
    } else if (key == "Object") {
        push_world_object(l, impl, a->object);
    } else if (key == "Clips") {
        lua_newtable(l);
        if (a->news.about)
            for (std::size_t i = 0; i < a->news.about->clips.size(); ++i) {
                const auto& clip = a->news.about->clips[i];
                lua_pushlstring(l, clip.data(), clip.size());
                lua_rawseti(l, -2, static_cast<int>(i) + 1);
            }
        lua_setreadonly(l, -1, true);
    } else if (key == "Parameters") {
        lua_newtable(l);
        if (a->news.about)
            for (std::size_t i = 0; i < a->news.about->parameters.size(); ++i) {
                const auto& p = a->news.about->parameters[i];
                lua_createtable(l, 0, 5);
                lua_pushlstring(l, p.name.data(), p.name.size());
                lua_setfield(l, -2, "Name");
                lua_pushstring(l, type_name(p.type));
                lua_setfield(l, -2, "Type");
                if (p.min) {
                    lua_pushnumber(l, *p.min);
                    lua_setfield(l, -2, "Min");
                }
                if (p.max) {
                    lua_pushnumber(l, *p.max);
                    lua_setfield(l, -2, "Max");
                }
                lua_setreadonly(l, -1, true);
                lua_rawseti(l, -2, static_cast<int>(i) + 1);
            }
        lua_setreadonly(l, -1, true);
    } else {
        return 0;
    }
    return 1;
}

int animator_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    auto* a = animator_of(impl, id);
    if (!a) return -1;
    using Type = AnimationNews::Parameter::Type;
    if (name == "Set") {
        const auto what = named(l, *a, "Animator:Set", false);
        float value = 0.0f;
        if (lua_type(l, 3) == LUA_TBOOLEAN) value = lua_toboolean(l, 3) ? 1.0f : 0.0f;
        else value = static_cast<float>(luaL_checknumber(l, 3));
        if (!std::isfinite(value)) raise(l, tr("Animator:Set: a number or true, false expected"));
        auto& values = a->asked.values;
        auto it = std::find_if(values.begin(), values.end(), [&](const auto& v) { return v.first == what; });
        if (it == values.end()) {
            if (values.size() >= most_values) raise(l, trf("Animator:Set: over %zu parameters", most_values));
            it = values.insert(values.end(), {what, value});
        } else if (it->second == value) {
            return 0;
        }
        it->second = value;
        a->given.reset();
        return 0;
    }
    if (name == "Get") {
        const auto what = named(l, *a, "Animator:Get", false);
        const auto* p = parameter_of(*a, what);
        const auto it = std::find_if(a->asked.values.begin(), a->asked.values.end(), [&](const auto& v) { return v.first == what; });
        if (it == a->asked.values.end() && !p) {
            lua_pushnil(l); // not known before its model is in
            return 1;
        }
        const float value = it != a->asked.values.end() ? it->second : p->otherwise;
        if (p && p->type == Type::boolean) lua_pushboolean(l, value != 0.0f);
        else lua_pushnumber(l, value);
        return 1;
    }
    if (name == "Fire") {
        const auto what = named(l, *a, "Animator:Fire", true);
        auto& fired = a->asked.fired;
        auto it = std::find_if(fired.begin(), fired.end(), [&](const auto& f) { return f.first == what; });
        if (it == fired.end()) {
            if (fired.size() >= most_values) raise(l, trf("Animator:Fire: over %zu triggers", most_values));
            it = fired.insert(fired.end(), {what, 0u});
        }
        ++it->second;
        a->given.reset();
        return 0;
    }
    if (name == "State") {
        const std::string machine = luaL_optstring(l, 2, "");
        const auto& states = a->news.states;
        const auto it = machine.empty() ? states.begin() : std::find_if(states.begin(), states.end(), [&](const auto& s) { return s.first == machine; });
        if (it == states.end()) lua_pushnil(l);
        else lua_pushlstring(l, it->second.data(), it->second.size());
        return 1;
    }
    if (name == "On") {
        std::size_t length = 0;
        const char* text = luaL_checklstring(l, 2, &length);
        const std::string event(text, length);
        luaL_checktype(l, 3, LUA_TFUNCTION);
        auto& mod = running(l, "Animator:On");
        auto it = a->handlers.find(event);
        if (it == a->handlers.end()) {
            if (a->handlers.size() >= most_values) raise(l, trf("Animator:On: over %zu events", most_values));
            it = a->handlers.emplace(event, impl.new_event("Animator.On " + event, EventSide::client)).first;
        }
        lua_remove(l, 2);
        impl.push_event(l, it->second, mod.key);
        lua_replace(l, 1);
        return connect_event(l, false);
    }
    if (name == "Destroy") {
        auto& as = as_of(impl);
        for (const auto& [_, event] : a->handlers) impl.drop_event(event);
        as.by_object.erase(a->object);
        as.animators.erase(id);
        impl.host->forget(as.animator, id);
        return 0;
    }
    return -1;
}

int anim_of(lua_State* l) {
    auto& impl = impl_of(l);
    if (impl.side != Side::client) raise(l, tr("anim.Of is the player's (client/): the server does not draw"));
    auto& mod = running(l, "anim.Of");
    auto& as = as_of(impl);
    std::uint64_t object = 0;
    if (const auto* target = to_handle(l, 1))
        if (const auto found = object_of_handle(impl, *target)) object = *found;
    if (object == 0) raise(l, tr("anim.Of: a world object or a component of one expected"));
    std::string graph;
    std::uint32_t seed = static_cast<std::uint32_t>(object);
    if (!lua_isnoneornil(l, 2)) {
        luaL_checktype(l, 2, LUA_TTABLE);
        lua_getfield(l, 2, "Graph");
        if (!lua_isnil(l, -1)) {
            const std::string path = luaL_checkstring(l, -1);
            const auto file = file_of_side(mod, path, "client");
            if (!file) raise(l, trf("anim.Of: no file %s in mod %s (its client/ or shared/)", path.c_str(), mod.id().c_str()));
            graph = *file;
        }
        lua_pop(l, 1);
        lua_getfield(l, 2, "Seed");
        if (!lua_isnil(l, -1)) seed = static_cast<std::uint32_t>(static_cast<std::int64_t>(luaL_checknumber(l, -1)));
        lua_pop(l, 1);
    }
    if (const auto it = as.by_object.find(object); it != as.by_object.end()) {
        // One graph an object: whoever asks gets it.
        const auto& has = as.animators.at(it->second);
        if (!graph.empty() && (has.asked.graph != graph || has.asked.files != mod.source.files))
            raise(l, trf("anim.Of: mod %s plays another graph on this object: Destroy its Animator first", impl.by_key(has.mod).id().c_str()));
        impl.host->push_handle(l, as.animator, it->second);
        return 1;
    }
    std::size_t count = 0;
    for (const auto& [_, a] : as.animators) count += a.mod == mod.key ? 1 : 0;
    if (count >= impl.limits.animators) raise(l, trf("anim.Of: over %zu animated objects at once (the limit): Destroy one first", impl.limits.animators));
    const auto id = impl.new_id();
    auto& a = as.animators[id];
    a.mod = mod.key;
    a.object = object;
    a.asked.key = id;
    a.asked.graph = std::move(graph);
    if (!a.asked.graph.empty()) a.asked.files = mod.source.files;
    a.asked.seed = seed;
    as.by_object[object] = id;
    impl.host->push_handle(l, as.animator, id);
    return 1;
}

int anim_index(lua_State* l) {
    const std::string key = luaL_checkstring(l, 2);
    raise(l, trf("anim has no member '%s'", key.c_str()));
}

void drop(ModHost::Impl& impl, const std::uint64_t id) {
    auto& as = as_of(impl);
    const auto it = as.animators.find(id);
    if (it == as.animators.end()) return;
    for (const auto& [_, event] : it->second.handlers) impl.drop_event(event);
    as.by_object.erase(it->second.object);
    as.animators.erase(it);
    impl.host->forget(as.animator, id);
}

} // namespace

void open_anim(ModHost::Impl& impl) {
    impl.anim_state = std::make_shared<AnimState>();
    auto* i = &impl;
    HandleKind k;
    k.name = "Animator";
    k.server_state = false;
    k.find = [i](const std::uint64_t id) -> void* { return animator_of(*i, id); };
    k.get = [i](lua_State* l, const std::uint64_t id, const std::string_view key) { return animator_get(l, *i, id, key); };
    k.call = [i](lua_State* l, const std::uint64_t id, const std::string_view key) { return animator_call(l, *i, id, key); };
    impl.anim_state->animator = impl.host->add_handle_kind(std::move(k));
}

void push_anim(lua_State* l, ModHost::Impl& impl, Mod& mod) {
    (void)impl;
    (void)mod;
    lua_createtable(l, 0, 1);
    set_function(l, "Of", anim_of);
    lua_createtable(l, 0, 2);
    lua_pushcfunction(l, anim_index, "anim.__index");
    lua_setfield(l, -2, "__index");
    lua_pushstring(l, "locked");
    lua_setfield(l, -2, "__metatable");
    lua_setreadonly(l, -1, true);
    lua_setmetatable(l, -2);
    lua_setreadonly(l, -1, true);
}

void anim_frame(ModHost::Impl& impl) {
    if (!impl.anim_state) return;
    auto& as = as_of(impl);
    std::vector<std::uint64_t> gone;
    for (const auto& [id, a] : as.animators)
        if (!object_pose(impl, a.object)) gone.push_back(id);
    for (const auto id : gone) drop(impl, id);
    for (auto& news : std::exchange(as.said, {})) {
        auto* a = animator_of(impl, news.key);
        if (!a) continue;
        if (!news.about) news.about = a->news.about;
        const bool wrong = !news.error.empty() && news.error != a->news.error;
        a->news = std::move(news);
        if (wrong) impl.note(impl.by_key(a->mod), LogLevel::warning, trf("anim: %s", a->news.error.c_str()));
        // A handler may destroy it, or make others.
        const auto id = a->news.key;
        const auto events = std::exchange(a->news.events, {});
        for (std::size_t k = 0; k < events.size() && k < most_events; ++k) {
            const auto* now = animator_of(impl, id);
            if (!now) break;
            const auto handler = now->handlers.find(events[k]);
            if (handler == now->handlers.end()) continue;
            const auto& name = events[k];
            impl.fire(handler->second, [&name](lua_State* l) {
                lua_pushlstring(l, name.data(), name.size());
                return 1;
            });
        }
    }
}

void anim_mod_gone(ModHost::Impl& impl, Mod& mod) {
    if (!impl.anim_state) return;
    std::vector<std::uint64_t> its;
    for (const auto& [id, a] : as_of(impl).animators)
        if (a.mod == mod.key) its.push_back(id);
    for (const auto id : its) drop(impl, id);
}

std::map<std::uint64_t, std::shared_ptr<const DrawnAnimation>> object_animations(const ModHost::Impl& impl) {
    std::map<std::uint64_t, std::shared_ptr<const DrawnAnimation>> out;
    if (!impl.anim_state) return out;
    for (auto& [_, a] : impl.anim_state->animators) {
        if (!a.given) a.given = std::make_shared<const DrawnAnimation>(a.asked);
        out.emplace(a.object, a.given);
    }
    return out;
}

void ModHost::animations_said(std::vector<AnimationNews> news) {
    auto& said = impl_->anim_state->said;
    if (said.empty()) {
        said = std::move(news);
        return;
    }
    // Frames drawn while the mods stood: the last word, all the events.
    for (auto& n : news) {
        const auto it = std::find_if(said.begin(), said.end(), [&](const auto& s) { return s.key == n.key; });
        if (it == said.end()) {
            said.push_back(std::move(n));
            continue;
        }
        if (!n.about) n.about = it->about;
        auto events = std::move(it->events);
        for (auto& e : n.events)
            if (events.size() < most_events) events.push_back(std::move(e));
        n.events = std::move(events);
        *it = std::move(n);
    }
}

} // namespace openrts::mods
