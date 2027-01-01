// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "host_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>

#include <luacode.h>

#include <openrts/core/thread_time.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/script/luau.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::mods {

using ui::tr;
using ui::trf;

const char* to_string(const Side side) noexcept {
    return side == Side::server ? "server" : "client";
}

const char* to_string(const Refusal refusal) noexcept {
    switch (refusal) {
    case Refusal::rights: return "rights";
    case Refusal::stale: return "stale";
    case Refusal::conflict: return "conflict";
    case Refusal::rule: return "rule";
    case Refusal::limit: return "limit";
    default: return "none";
    }
}

ModHost::Impl& impl_of(lua_State* l) {
    return *static_cast<ModHost::Impl*>(lua_callbacks(l)->userdata);
}

namespace {

constexpr const char* stack_mark = "\nstack:\n";

// Luau's allocations: a mod's memory category held to its limit while its
// code runs (lua_totalbytes counts by category; frees always pass).
void* allocate(void* data, void* block, const std::size_t old_size, const std::size_t new_size) {
    auto* impl = static_cast<ModHost::Impl*>(data);
    if (new_size == 0) {
        std::free(block);
        return nullptr;
    }
    if (new_size > old_size && impl->limit_category > 0 && impl->main) {
        // A reload: the old version's bytes are counted beside the new one's
        // until the switch (allowance, the old version's).
        const std::size_t used = lua_totalbytes(impl->main, impl->limit_category);
        if (used + (new_size - old_size) > impl->limits.memory + impl->allowance_of(impl->limit_category)) return nullptr;
    }
    return std::realloc(block, new_size);
}

// Luau calls it at safe points while code runs (gc < 0): at every call,
// return and loop round, an operation each. A call past its operations is
// stopped: the same on any computer. The limit stays out, so a pcall inside
// the script that catches the error cannot keep it running. Apart from
// that the watchdog: a call that has run for longer than a hang's real
// time (a clock read costs more than such a round itself, so every 64th
// time; once out, every time: else the 64th could always fall inside a
// loop a pcall catches, and the loop around it would run for ever).
//
// And the collector helped along: Luau has no collection when memory runs
// out, and its pace follows the whole state, so one mod's large live data
// left another's garbage uncollected past its limit (2026-12-18, the
// misbehaving mods' test). A mod over half its memory does 16 times as much
// of the collector's work as it allocates, 64 KB at a time.
void interrupt(lua_State* l, const int gc) {
    if (gc >= 0) return;
    auto& impl = impl_of(l);
    const std::uint64_t ops = ++impl.ops;
    if (ops > impl.ops_limit) {
        impl.ops_limit = 0; // out: until the outermost call ends
        if (!impl.timed_out) impl.timed_out = impl.running;
        luaL_error(l, "%s", tr("the script ran past its operations limit"));
    }
    const bool late = impl.deadline == Clock::time_point::min();
    if (!late && (ops & 63u) != 0) return;
    if (late || (impl.deadline != Clock::time_point::max() && Clock::now() > impl.deadline)) {
        impl.deadline = Clock::time_point::min(); // out: until the outermost call ends
        impl.hung = true;
        if (!impl.timed_out) impl.timed_out = impl.running;
        luaL_error(l, "%s", tr("the script hung: it ran past its real time limit"));
    }
    auto* mod = impl.running;
    if (!mod || impl.limit_category <= 0) return;
    const std::size_t used = lua_totalbytes(impl.main, impl.limit_category);
    if (used < mod->assisted) mod->assisted = used;
    if (used <= impl.limits.memory / 2 || used - mod->assisted < (64u << 10)) return;
    const auto work_kb = std::min<std::size_t>(((used - mod->assisted) * 16) >> 10, std::size_t{1} << 20);
    lua_gc(l, LUA_GCSTEP, static_cast<int>(work_kb));
    mod->assisted = lua_totalbytes(impl.main, impl.limit_category);
}

std::int16_t user_atom(lua_State*, const char* text, const std::size_t length) {
    return atom_of(text, length);
}

// A coroutine is its mod's: the mod's code (handles' own tables) and memory.
void user_thread(lua_State* parent, lua_State* thread) {
    if (parent) lua_setthreaddata(thread, lua_getthreaddata(parent));
}

// The error handler: the message and the stack where it happened.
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

std::string first_line(const std::string& text) {
    return text.substr(0, text.find('\n'));
}

// The key of the mod version a closure belongs to (its first upvalue).
std::size_t mod_key(lua_State* l, const int upvalue = 1) {
    return static_cast<std::size_t>(lua_tonumber(l, lua_upvalueindex(upvalue)));
}

// --- MOD ---------------------------------------------------------------

struct ModInfoUserdata {
    std::size_t mod{};
};

Mod& info_mod(lua_State* l) {
    auto* info = static_cast<ModInfoUserdata*>(lua_touserdatatagged(l, 1, tag_mod_info));
    if (!info) luaL_error(l, "MOD expected");
    return impl_of(l).live(l, info->mod);
}

int mod_info_index(lua_State* l) {
    auto& impl = impl_of(l);
    auto& mod = info_mod(l);
    const auto& m = mod.source.manifest;
    const std::string_view key = luaL_checkstring(l, 2);
    const auto text = [l](const std::string& value) {
        lua_pushlstring(l, value.data(), value.size());
        return 1;
    };
    if (key == "Id") return text(m.id);
    if (key == "Name") return text(m.name);
    if (key == "Version") return text(m.version);
    if (key == "Api") return text(m.api);
    if (key == "Side") return text(to_string(impl.side));
    if (key == "Settings") {
        lua_getref(l, mod.settings);
        return 1;
    }
    if (key == "SettingsChanged") {
        impl.push_event(l, mod.settings_changed, mod.key);
        return 1;
    }
    if (key == "Unloading") {
        impl.push_event(l, mod.unloading, mod.key);
        return 1;
    }
    if (key == "Save" || key == "Load") {
        const int ref = key == "Save" ? mod.save : mod.load;
        if (ref == LUA_NOREF) lua_pushnil(l);
        else lua_getref(l, ref);
        return 1;
    }
    luaL_error(l, "%s", trf("MOD has no member '%s'", std::string(key).c_str()).c_str());
}

int mod_info_newindex(lua_State* l) {
    auto& mod = info_mod(l);
    const std::string_view key = luaL_checkstring(l, 2);
    if (key != "Save" && key != "Load")
        luaL_error(l, "%s", trf("MOD.%s is read only: a mod sets only MOD.Save and MOD.Load", std::string(key).c_str()).c_str());
    if (!lua_isnil(l, 3) && !lua_isfunction(l, 3)) luaL_error(l, "%s", trf("MOD.%s: a function or nil expected", std::string(key).c_str()).c_str());
    int& ref = key == "Save" ? mod.save : mod.load;
    if (ref != LUA_NOREF) lua_unref(l, ref);
    ref = lua_isnil(l, 3) ? LUA_NOREF : lua_ref(l, 3);
    return 0;
}

int mod_info_tostring(lua_State* l) {
    lua_pushstring(l, ("MOD " + info_mod(l).id()).c_str());
    return 1;
}

// --- print, tr, trf -----------------------------------------------------

std::string joined_arguments(lua_State* l, const int from) {
    std::string text;
    const int top = lua_gettop(l);
    for (int i = from; i <= top; ++i) {
        std::size_t length = 0;
        const char* part = luaL_tolstring(l, i, &length);
        if (i > from) text += '\t';
        text.append(part, length);
        lua_pop(l, 1);
    }
    return text;
}

// print → util.Log.Info of the mod whose code runs (its thread's). A global:
// with the frozen globals' imports resolved at load, a mod's own print
// in its environment would be passed over.
int mod_print(lua_State* l) {
    auto& impl = impl_of(l);
    const auto text = joined_arguments(l, 1);
    if (auto* mod = impl.mod_of(l)) impl.note(*mod, LogLevel::info, text);
    else impl.write(LogLevel::info, text);
    return 0;
}

const std::string& mod_text(const Mod& mod, const std::string& key) {
    const auto it = mod.texts.find(key);
    return it == mod.texts.end() ? key : it->second;
}

int mod_tr(lua_State* l) {
    const auto& mod = impl_of(l).live(l, mod_key(l));
    const std::string key = luaL_checkstring(l, 1);
    const auto& text = mod_text(mod, key);
    lua_pushlstring(l, text.data(), text.size());
    return 1;
}

// trf(key, ...): {1}, {2} ... filled with the arguments as tostring gives them.
int mod_trf(lua_State* l) {
    const auto& mod = impl_of(l).live(l, mod_key(l));
    const std::string key = luaL_checkstring(l, 1);
    const auto& pattern = mod_text(mod, key);
    std::string out;
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] == '{') {
            const auto close = pattern.find('}', i);
            if (close != std::string::npos && close > i + 1 && close - i <= 4) {
                const auto digits = pattern.substr(i + 1, close - i - 1);
                if (std::all_of(digits.begin(), digits.end(), [](const char c) { return c >= '0' && c <= '9'; })) {
                    const int n = std::atoi(digits.c_str());
                    if (n >= 1 && n + 1 <= lua_gettop(l)) {
                        std::size_t length = 0;
                        const char* part = luaL_tolstring(l, n + 1, &length);
                        out.append(part, length);
                        lua_pop(l, 1);
                    }
                    i = close;
                    continue;
                }
            }
        }
        out.push_back(pattern[i]);
    }
    lua_pushlstring(l, out.data(), out.size());
    return 1;
}

// --- require --------------------------------------------------------------

// Stages of the modules not built yet (docs/mods-api.md §1.7).
int stage_of(const std::string_view module) {
    (void)module; // every module of the plan is built (stage 3, 2026-12-18); their later members say their stage
    return 0;
}

// "a/b/../c" from `folder`: nullopt above the mod's root.
std::optional<std::string> resolve_path(const std::string_view folder, const std::string_view relative) {
    std::vector<std::string> parts;
    const auto add = [&parts](const std::string_view path) {
        std::size_t at = 0;
        while (at <= path.size()) {
            const auto slash = path.find('/', at);
            const auto part = path.substr(at, slash == std::string_view::npos ? std::string_view::npos : slash - at);
            if (part == "..") {
                if (parts.empty()) return false;
                parts.pop_back();
            } else if (!part.empty() && part != ".") {
                parts.emplace_back(part);
            }
            if (slash == std::string_view::npos) break;
            at = slash + 1;
        }
        return true;
    };
    if (!add(folder) || !add(relative)) return std::nullopt;
    std::string out;
    for (const auto& part : parts) out += (out.empty() ? "" : "/") + part;
    return out;
}

std::string folder_of(const std::string& file) {
    const auto slash = file.rfind('/');
    return slash == std::string::npos ? std::string{} : file.substr(0, slash);
}

int mod_require(lua_State* l) {
    auto& impl = impl_of(l);
    auto& mod = impl.live(l, mod_key(l));
    const std::string file = lua_tostring(l, lua_upvalueindex(2));
    const std::string path = luaL_checkstring(l, 1);
    if (path.starts_with("@openrts/")) {
        impl.push_module(l, mod, path.substr(9));
        return 1;
    }
    if (path.starts_with("@native/")) {
        native_require(l, impl, mod, path.substr(8));
        return 1;
    }
    Mod* owner = &mod;
    std::optional<std::string> resolved;
    if (path.starts_with("@")) {
        const auto slash = path.find('/');
        const auto id = path.substr(1, slash == std::string::npos ? std::string::npos : slash - 1);
        if (slash == std::string::npos || slash + 1 >= path.size())
            luaL_error(l, "%s", trf("require(\"%s\"): \"@<mod id>/<path>\" expected", path.c_str()).c_str());
        if (id != mod.id() && !mod.source.manifest.depends_on(id))
            luaL_error(l, "%s", trf("require(\"%s\"): %s is not among the mod's dependencies (mod.json5)", path.c_str(), id.c_str()).c_str());
        owner = impl.find_for_require(id);
        if (!owner || owner->state == ModState::failed || !owner->started)
            luaL_error(l, "%s", trf("require(\"%s\"): mod %s is not loaded", path.c_str(), id.c_str()).c_str());
        resolved = resolve_path({}, path.substr(slash + 1));
    } else if (path.starts_with("./") || path.starts_with("../")) {
        resolved = resolve_path(folder_of(file), path);
    } else {
        luaL_error(l, "%s", trf("require(\"%s\"): a path starts with ./, ../, @openrts/ or @<mod id>/", path.c_str()).c_str());
    }
    if (!resolved || resolved->empty()) luaL_error(l, "%s", trf("require(\"%s\"): the path leaves the mod's folder", path.c_str()).c_str());
    impl.require_file(l, *owner, *resolved);
    return 1;
}

// A file's environment: its own globals, then the mod's (MOD, print, tr,
// trf), then the frozen libraries; require() knows the file.
void push_file_environment(lua_State* l, const Mod& mod, const std::string& file) {
    lua_newtable(l);
    lua_getref(l, mod.file_meta);
    lua_setmetatable(l, -2);
    lua_pushnumber(l, static_cast<double>(mod.key));
    lua_pushlstring(l, file.data(), file.size());
    lua_pushcclosure(l, mod_require, "require", 2);
    lua_setfield(l, -2, "require");
    // Only this file's chunk is loaded into it: imports may be resolved at load.
    lua_setsafeenv(l, -1, true);
}

std::optional<std::string> read_text(const Mod& mod, const std::string& path, std::string& error) {
    const auto virtual_path = core::VirtualPath::parse(path);
    if (!virtual_path) {
        error = trf("%s: not a path", path.c_str());
        return std::nullopt;
    }
    return mod.source.files->read(*virtual_path, &error);
}

bool exists(const Mod& mod, const std::string& path) {
    const auto virtual_path = core::VirtualPath::parse(path);
    return virtual_path && mod.source.files->exists(*virtual_path) && !mod.source.files->is_directory(*virtual_path);
}

// A string → string object of a locale file.
void read_texts(const Mod& mod, const std::string& path, std::map<std::string, std::string>& texts, ModHost::Impl& impl, Mod& owner) {
    if (!exists(mod, path)) return;
    std::string error;
    const auto text = read_text(mod, path, error);
    const auto parsed = text ? core::json5::parse(*text) : core::json5::ParseResult{};
    if (!text || !parsed.ok() || !parsed.value->is_object()) {
        impl.note(owner, LogLevel::warning, trf("%s not read: %s", path.c_str(), text ? parsed.error.c_str() : error.c_str()));
        return;
    }
    for (const auto& [key, value] : parsed.value->members) {
        if (value.is_string()) texts[key] = value.string;
    }
}

void push_settings(lua_State* l, const Manifest& manifest) {
    lua_createtable(l, 0, static_cast<int>(manifest.settings.size()));
    for (const auto& setting : manifest.settings) {
        push_json5(l, setting.value);
        lua_setfield(l, -2, pascal_case(setting.name).c_str());
    }
    lua_setreadonly(l, -1, true);
}

} // namespace

// --- Impl ------------------------------------------------------------------

void ModHost::Impl::write(const LogLevel level, const std::string& line) const {
    if (log) log(level, line);
    else std::cout << line << std::endl;
}

void ModHost::Impl::note(Mod& mod, const LogLevel level, const std::string& text) const {
    // The journal: at most log_lines_per_s lines a second (200 at once), the
    // rest counted and told once it may write again; the window keeps all.
    const auto now = Clock::now();
    if (mod.log_filled != Clock::time_point{})
        mod.log_tokens = std::min(200.0, mod.log_tokens + std::chrono::duration<double>(now - mod.log_filled).count() * limits.log_lines_per_s);
    mod.log_filled = now;
    if (mod.log_tokens < 1.0) {
        ++mod.log_skipped;
    } else {
        mod.log_tokens -= 1.0;
        if (mod.log_skipped > 0) {
            write(LogLevel::warning, trf("mod %s: %zu lines not written to the journal (over %.0f a second)", mod.id().c_str(), mod.log_skipped,
                                         limits.log_lines_per_s));
            mod.log_skipped = 0;
        }
        if (level == LogLevel::error) write(level, trf("mod %s: error: %s", mod.id().c_str(), text.c_str()));
    else if (level == LogLevel::warning) write(level, trf("mod %s: warning: %s", mod.id().c_str(), text.c_str()));
        else write(level, trf("mod %s: %s", mod.id().c_str(), text.c_str()));
    }
    auto& lines = mod.lines;
    lines.push_back(level == LogLevel::info ? text : std::string(level == LogLevel::error ? tr("error: ") : tr("warning: ")) + text);
    if (lines.size() > 64) lines.pop_front();
}

void ModHost::Impl::report_error(Mod& mod, const std::string& message) {
    ++mod.error_count;
    const auto line = first_line(message);
    for (auto& e : mod.errors) {
        if (first_line(e.text) == line) {
            ++e.count;
            return;
        }
    }
    mod.errors.push_back({message, 1});
    if (mod.errors.size() > 32) mod.errors.erase(mod.errors.begin());
    note(mod, LogLevel::error, message);
}

bool ModHost::Impl::call(Mod& mod, lua_State* thread, const int arguments, const int results, const std::uint64_t limit_ops, std::string& error) {
    const int base = lua_gettop(thread) - arguments;
    lua_getref(thread, traceback_ref);
    lua_insert(thread, base);
    Mod* const outer = running;
    const int outer_category = limit_category;
    const bool outermost = depth == 0;
    running = &mod;
    limit_category = mod.category;
    const std::uint64_t ops_began = ops;
    double cpu_began = 0.0;
    if (outermost) {
        ops_limit = limit_ops > UINT64_MAX - ops ? UINT64_MAX : ops + limit_ops;
        deadline = Clock::now() + limits.hang;
        hung = false;
        cpu_began = core::thread_cpu_ms();
    }
    ++depth;
    const int status = lua_pcall(thread, arguments, results, base);
    --depth;
    running = outer;
    limit_category = outer_category;
    // Its operations: a mod called from another's code is charged its own.
    if (outer != &mod) mod.tick_ops += ops - ops_began;
    if (outermost) {
        ops_limit = UINT64_MAX;
        deadline = Clock::time_point::max();
        // The processor's time of the whole call, to the mod that began it.
        mod.tick_ms += core::thread_cpu_ms() - cpu_began;
        // A mod whose code ran past its operations (or hung) is paused at
        // once: run again it would hold the tick or the frame up as long
        // every time (the admin or the player resumes it). Its main file
        // failing to load is the loader's.
        if (auto* late = std::exchange(timed_out, nullptr); late && late->started && late->state == ModState::running) {
            late->state = ModState::paused;
            late->why = hung ? trf("hung: one call ran past %lld ms of real time, paused", static_cast<long long>(limits.hang.count()))
                             : trf("ran past its operations limit (%llu in one call), paused", static_cast<unsigned long long>(limit_ops));
            note(*late, LogLevel::warning, late->why);
        }
        hung = false;
    }
    lua_remove(thread, base);
    if (status == LUA_OK) return true;
    std::size_t length = 0;
    const char* message = lua_isstring(thread, -1) ? lua_tolstring(thread, -1, &length) : nullptr;
    error = message ? std::string(message, length) : std::string(tr("an error that is not a text"));
    lua_pop(thread, 1);
    if (status == LUA_ERRMEM)
        error = trf("over its memory (%zu MB): %s", limits.memory >> 20, error.empty() ? tr("not enough memory") : error.c_str());
    return false;
}

Mod* ModHost::Impl::find(const std::string_view id) const noexcept {
    for (const auto& mod : mods) {
        if (mod->id() == id) return mod.get();
    }
    return nullptr;
}

Mod* ModHost::Impl::mod_of(lua_State* l) const noexcept {
    return static_cast<Mod*>(lua_getthreaddata(l));
}

Mod& ModHost::Impl::live(lua_State* l, const std::size_t key) const {
    Mod& mod = by_key(key);
    if (mod.retired)
        luaL_error(l, "%s", trf("mod %s was reloaded: this function is its old version's (reload the mods that use it)", mod.id().c_str()).c_str());
    return mod;
}

void ModHost::Impl::drop(Mod& mod, const ModState state, std::string why) {
    // Its documents, forms, sounds and keys (stage 3) first: their handlers go
    // below; a player's own objects it made (stage 4).
    view_mod_gone(*this, mod);
    anim_mod_gone(*this, mod);
    objects_mod_gone(*this, mod);
    native_mod_gone(*this, mod);
    for (auto& [_, event] : events) {
        std::erase_if(event.connections, [&](const Connection& c) {
            if (c.mod != mod.key) return false;
            lua_unref(main, c.function);
            return true;
        });
    }
    for (auto it = timers.begin(); it != timers.end();) {
        if (it->second.mod == mod.key) {
            lua_unref(main, it->second.function);
            it = timers.erase(it);
        } else {
            ++it;
        }
    }
    mod.timer_count = 0;
    mod.connection_count = 0;
    // Its commands not applied yet; a retired version's decided ones too:
    // their Finished was the old code's (§9.3, step 5).
    std::erase_if(commands, [&](CommandRecord& r) {
        if (r.mod != mod.key || (r.decided && !mod.retired)) return false;
        lua_unref(main, r.table);
        drop_event(r.finished);
        return true;
    });
    for (auto& [_, ref] : mod.modules) {
        if (ref != LUA_NOREF) lua_unref(main, ref);
    }
    mod.modules.clear();
    mod.state = state;
    mod.why = std::move(why);
}

void ModHost::Impl::push_module(lua_State* caller, Mod& mod, const std::string& name) {
    const std::string key = "@openrts/" + name;
    if (const auto it = mod.modules.find(key); it != mod.modules.end()) {
        lua_getref(caller, it->second);
        return;
    }
    // Made on the mod's thread: its memory.
    lua_State* l = mod.thread;
    if (name == "util") push_util(l, *this, mod);
    else if (name == "time") push_time(l, *this, mod);
    else if (name == "world") push_world(l, *this, mod);
    else if (name == "components") push_components(l, *this, mod);
    else if (name == "trains") push_trains(l, *this, mod);
    else if (name == "track") push_track(l, *this, mod);
    else if (name == "players") push_players(l, *this, mod);
    else if (name == "net") push_net(l, *this, mod);
    else if (name == "storage") push_storage(l, *this, mod);
    else if (name == "ui") push_ui(l, *this, mod);
    else if (name == "sound") push_sound(l, *this, mod);
    else if (name == "input") push_input(l, *this, mod);
    else if (name == "render") push_render(l, *this, mod);
    else if (name == "anim") push_anim(l, *this, mod);
    else if (const auto extra = extra_modules.find(name); extra != extra_modules.end()) {
        extra->second(l);
        if (lua_istable(l, -1)) lua_setreadonly(l, -1, true);
    } else if (const int stage = stage_of(name); stage > 0) {
        luaL_error(caller, "%s",
                   trf("require(\"@openrts/%s\"): this module comes with stage %d of the mods' API; this openRTS does not have it yet", name.c_str(),
                       stage)
                       .c_str());
    } else {
        luaL_error(caller, "%s", trf("require(\"@openrts/%s\"): openRTS has no such module", name.c_str()).c_str());
    }
    mod.modules[key] = lua_ref(l, -1);
    if (l != caller) lua_xmove(l, caller, 1);
}

void ModHost::Impl::require_file(lua_State* caller, Mod& owner, const std::string& path) {
    // The file: as named, else with .luau, else its folder's init.luau.
    std::string file;
    for (const auto& candidate : path.ends_with(".luau") ? std::vector<std::string>{path} : std::vector<std::string>{path + ".luau", path + "/init.luau"}) {
        if (exists(owner, candidate)) {
            file = candidate;
            break;
        }
    }
    if (file.empty()) luaL_error(caller, "%s", trf("require: no file %s in mod %s", path.c_str(), owner.id().c_str()).c_str());
    const auto key = core::fold_case(file);
    if (const auto it = owner.modules.find(key); it != owner.modules.end()) {
        if (it->second == LUA_NOREF) {
            std::string chain;
            for (const auto& f : owner.loading) chain += f + " → ";
            luaL_error(caller, "%s", trf("require: a cycle: %s%s", chain.c_str(), file.c_str()).c_str());
        }
        lua_getref(caller, it->second);
        return;
    }
    // Only the mod's script folders, and only this side's.
    const auto top = core::fold_case(file.substr(0, file.find('/')));
    const bool both = top == "shared" || top == "components";
    if (!both && top != "server" && top != "client")
        luaL_error(caller, "%s", trf("require: %s: a mod's scripts are in its shared/, server/, client/ and components/", file.c_str()).c_str());
    if (!both && top != to_string(side))
        luaL_error(caller, "%s",
                   (side == Side::server ? trf("require: %s runs at the players only (client/)", file.c_str())
                                         : trf("require: %s runs on the server only (server/)", file.c_str()))
                       .c_str());
    std::string error;
    const auto source = read_text(owner, file, error);
    if (!source) luaL_error(caller, "%s", error.c_str());
    const auto chunk = script::compile(*source, file, error, nullptr, 2);
    if (!chunk) luaL_error(caller, "%s", error.c_str());
    // The owner's code runs on the owner's thread (its memory, its handles'
    // tables); the requiring mod's own file on its own thread.
    lua_State* l = &owner == mod_of(caller) ? caller : owner.thread;
    owner.modules[key] = LUA_NOREF;
    owner.loading.push_back(file);
    push_file_environment(l, owner, file);
    const std::string name = "=" + file;
    const int load_status = luau_load(l, name.c_str(), chunk->bytecode.data(), chunk->bytecode.size(), -1);
    lua_remove(l, -2); // the environment
    bool ok = load_status == 0;
    if (ok) chunk_loaded(*this, owner, l, file);
    if (!ok) {
        error = lua_isstring(l, -1) ? lua_tostring(l, -1) : file + ": not loaded";
        lua_pop(l, 1);
    } else {
        ok = call(owner, l, 0, 1, limits.call_ops, error);
    }
    owner.loading.pop_back();
    if (!ok) {
        owner.modules.erase(key);
        lua_pushlstring(caller, error.data(), error.size());
        lua_error(caller);
    }
    if (lua_isnil(l, -1)) {
        lua_pop(l, 1);
        owner.modules.erase(key);
        luaL_error(caller, "%s", trf("require: %s gave nothing back (a module ends with return ...)", file.c_str()).c_str());
    }
    owner.modules[key] = lua_ref(l, -1);
    if (l != caller) lua_xmove(l, caller, 1);
}

bool ModHost::Impl::start(Mod& mod, std::string& failure) {
    lua_State* l = main;
    mod.stamp = script_stamp(mod.source);
    native_declared(*this, mod);
    mod.thread = lua_newthread(l);
    mod.thread_ref = lua_ref(l, -1);
    lua_pop(l, 1);
    lua_setthreaddata(mod.thread, &mod);
    lua_setmemcat(mod.thread, mod.category);
    lua_State* t = mod.thread;
    mod.settings_changed = new_event("MOD.SettingsChanged", EventSide::both);
    mod.unloading = new_event("MOD.Unloading", EventSide::both);
    // The mod's texts: the player's language over Russian.
    read_texts(mod, "locale/ru.json5", mod.texts, *this, mod);
    if (ui::ui_language() == ui::UiLanguage::english) read_texts(mod, "locale/en.json5", mod.texts, *this, mod);
    // MOD, its settings.
    push_settings(t, mod.source.manifest);
    mod.settings = lua_ref(t, -1);
    lua_pop(t, 1);
    auto* info = static_cast<ModInfoUserdata*>(lua_newuserdatataggedwithmetatable(t, sizeof(ModInfoUserdata), tag_mod_info));
    info->mod = mod.key;
    mod.info = lua_ref(t, -1);
    lua_pop(t, 1);
    // Its environment under every file's: MOD, print, tr, trf; the
    // libraries' frozen globals under it.
    lua_newtable(t);
    lua_getref(t, mod.info);
    lua_setfield(t, -2, "MOD");
    for (const auto& [name, function] :
         std::initializer_list<std::pair<const char*, lua_CFunction>>{{"tr", mod_tr}, {"trf", mod_trf}, {"component", component_global}}) {
        lua_pushnumber(t, static_cast<double>(mod.key));
        lua_pushcclosure(t, function, name, 1);
        lua_setfield(t, -2, name);
    }
    lua_newtable(t);
    lua_pushvalue(t, LUA_GLOBALSINDEX);
    lua_setfield(t, -2, "__index");
    lua_setreadonly(t, -1, true);
    lua_setmetatable(t, -2);
    lua_setreadonly(t, -1, true);
    mod.base = lua_ref(t, -1);
    lua_newtable(t);
    lua_pushvalue(t, -2);
    lua_setfield(t, -2, "__index");
    lua_setreadonly(t, -1, true);
    mod.file_meta = lua_ref(t, -1);
    lua_pop(t, 2);
    lua_newtable(t);
    mod.own_tables = lua_ref(t, -1);
    lua_pop(t, 1);
    // Its components (stage 4): each file of components/ a class named as
    // the file, COMPONENT in its environment; before the main files, which
    // may make objects with them.
    if (const auto folder = core::VirtualPath::parse("components"); folder && mod.source.files->is_directory(*folder)) {
        std::vector<core::VirtualPath> files;
        for (const auto& entry : mod.source.files->list(*folder)) {
            if (!entry.directory && core::fold_case(std::string(entry.path.extension())) == ".luau") files.push_back(entry.path);
        }
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.str() < b.str(); });
        for (const auto& path : files) {
            const std::string filename(path.filename());
            const std::string file = "components/" + filename;
            const std::string name = filename.substr(0, filename.size() - path.extension().size());
            std::string error;
            const auto source = read_text(mod, file, error);
            const auto chunk = source ? script::compile(*source, file, error, nullptr, 2) : std::nullopt;
            bool ok = chunk.has_value();
            if (ok) {
                push_file_environment(t, mod, file);
                ok = push_component_class(t, *this, mod, name, error);
                if (!ok) {
                    lua_pop(t, 1);
                    error = file + ": " + error;
                } else {
                    const int klass = lua_ref(t, -1);
                    lua_setfield(t, -2, "COMPONENT");
                    const std::string chunk_name = "=" + file;
                    ok = luau_load(t, chunk_name.c_str(), chunk->bytecode.data(), chunk->bytecode.size(), -1) == 0;
                    lua_remove(t, -2);
                    if (ok) chunk_loaded(*this, mod, t, file);
                    if (!ok) {
                        error = lua_isstring(t, -1) ? lua_tostring(t, -1) : file;
                        lua_pop(t, 1);
                        lua_unref(t, klass);
                    } else {
                        mod.modules[core::fold_case(file)] = LUA_NOREF;
                        mod.loading.push_back(file);
                        ok = call(mod, t, 0, 0, limits.main_file_ops, error);
                        mod.loading.pop_back();
                        // require() of the file gives its class.
                        if (ok) mod.modules[core::fold_case(file)] = klass;
                        else {
                            mod.modules.erase(core::fold_case(file));
                            lua_unref(t, klass);
                        }
                    }
                }
            }
            if (!ok) {
                report_error(mod, error);
                failure = first_line(error);
                drop(mod, ModState::failed, failure);
                return false;
            }
        }
    }
    if (catalog_only) {
        std::string error;
        if (!finish_classes(*this, mod, error)) {
            report_error(mod, error);
            failure = first_line(error);
            drop(mod, ModState::failed, failure);
            return false;
        }
        mod.started = true;
        return true;
    }
    // Its main files: shared/main.luau, then its side's.
    for (const std::string file : {std::string("shared/main.luau"), std::string(to_string(side)) + "/main.luau"}) {
        if (!exists(mod, file)) continue;
        std::string error;
        const auto source = read_text(mod, file, error);
        const auto chunk = source ? script::compile(*source, file, error, nullptr, 2) : std::nullopt;
        bool ok = chunk.has_value();
        if (ok) {
            push_file_environment(t, mod, file);
            const std::string name = "=" + file;
            ok = luau_load(t, name.c_str(), chunk->bytecode.data(), chunk->bytecode.size(), -1) == 0;
            lua_remove(t, -2);
            if (ok) chunk_loaded(*this, mod, t, file);
            if (!ok) {
                error = lua_isstring(t, -1) ? lua_tostring(t, -1) : file;
                lua_pop(t, 1);
            } else {
                mod.modules[core::fold_case(file)] = LUA_NOREF;
                mod.loading.push_back(file);
                ok = call(mod, t, 0, 1, limits.main_file_ops, error);
                mod.loading.pop_back();
                if (ok) {
                    // A main file may give something back; require() of it gives that.
                    if (lua_isnil(t, -1)) lua_pushboolean(t, 1), lua_remove(t, -2);
                    mod.modules[core::fold_case(file)] = lua_ref(t, -1);
                    lua_pop(t, 1);
                }
            }
        }
        if (!ok) {
            report_error(mod, error);
            failure = first_line(error);
            drop(mod, ModState::failed, failure);
            return false;
        }
    }
    // Its classes described now their main files ran (a class the main
    // files used is already).
    if (std::string error; !finish_classes(*this, mod, error)) {
        report_error(mod, error);
        failure = first_line(error);
        drop(mod, ModState::failed, failure);
        return false;
    }
    mod.started = true;
    mod.window_start = Clock::now();
    return true;
}

namespace {

// Every script a side runs of `mod` compiled (a reload's first step):
// shared/, components/ and the side's folder; false and the first error.
bool compile_scripts(const ModSource& mod, const Side side, std::string& error) {
    std::function<bool(const core::VirtualPath&)> walk = [&](const core::VirtualPath& folder) {
        for (const auto& entry : mod.files->list(folder)) {
            if (entry.directory) {
                if (!walk(entry.path)) return false;
                continue;
            }
            if (core::fold_case(std::string(entry.path.extension())) != ".luau") continue;
            const auto source = mod.files->read(entry.path, &error);
            if (!source || !script::compile(*source, entry.path.str(), error)) return false;
        }
        return true;
    };
    for (const char* folder : {"shared", "components", to_string(side)}) {
        const auto path = core::VirtualPath::parse(folder);
        if (path && mod.files->is_directory(*path) && !walk(*path)) return false;
    }
    return true;
}

} // namespace

void ModHost::Impl::retire(Mod& mod) {
    net_mod_gone(*this, mod);
    mod.retired = true;
    chunks_gone(*this, mod);
    drop(mod, ModState::failed, tr("replaced by its new version"));
    drop_event(mod.settings_changed);
    drop_event(mod.unloading);
    for (int* ref : {&mod.thread_ref, &mod.own_tables, &mod.save, &mod.load}) {
        lua_unref(main, *ref);
        *ref = LUA_NOREF;
    }
    mod.thread = nullptr;
}

Mod* ModHost::Impl::find_for_require(const std::string_view id) const noexcept {
    for (const auto& s : staged) {
        if (s.mod && s.mod->id() == id) return s.mod.get();
    }
    return find(id);
}

std::unique_ptr<Mod> ModHost::Impl::stage_one(const std::size_t slot, const bool keep_state, std::string& why) {
    Mod& old = *mods.at(slot);
    const std::string id = old.id();
    const bool was_running = old.started && old.state != ModState::failed;
    std::vector<std::string> problems;
    auto fresh = open_mod(old.source.location, id, old.source.from, problems);
    if (!fresh) {
        why = problems.empty() ? std::string(tr("its mod.json5 is gone")) : problems.front();
        return nullptr;
    }
    if (auto mismatch = api_mismatch(fresh->manifest); !mismatch.empty()) {
        why = std::move(mismatch);
        return nullptr;
    }
    // Its dependencies loaded before it: their new versions when the same
    // reload makes them.
    for (const auto& [dependency, lowest] : fresh->manifest.dependencies) {
        const auto* d = find_for_require(dependency);
        if (!d || !d->started || d->state == ModState::failed || d->index >= old.index) {
            why = trf("its dependency %s is not loaded before it", dependency.c_str());
            return nullptr;
        }
        if (!lowest.empty() && compare_versions(d->source.manifest.version, lowest) < 0) {
            why = trf("it needs %s %s or newer, there is %s", dependency.c_str(), lowest.c_str(), d->source.manifest.version.c_str());
            return nullptr;
        }
    }
    // The values chosen now, where the new mod.json5 still has the setting
    // and they fit it.
    for (auto& setting : fresh->manifest.settings) {
        for (const auto& was : old.source.manifest.settings) {
            if (was.name == setting.name && !same_value(was.value, was.initial) && setting.fits(was.value)) setting.value = was.value;
        }
    }
    // 1. Every script compiled.
    std::string error;
    if (!compile_scripts(*fresh, side, error)) {
        why = first_line(error);
        return nullptr;
    }
    // 2. The running version's state; it only reads.
    int saved = LUA_NOREF;
    if (keep_state && was_running && old.save != LUA_NOREF) {
        lua_getref(old.thread, old.save);
        if (!call(old, old.thread, 0, 1, limits.call_ops, error)) {
            report_error(old, error);
            why = trf("MOD.Save: %s", first_line(error).c_str());
            return nullptr;
        }
        saved = lua_ref(old.thread, -1);
        lua_pop(old.thread, 1);
    }
    // 3. The new version aside, in the old one's place in the load order and
    // its memory (both counted until the switch); its main files, then
    // MOD.Load(saved). Nothing of it fires before the switch: no tick runs
    // in between.
    auto made = std::make_unique<Mod>();
    made->index = old.index;
    made->key = keyed.size();
    made->category = old.category;
    made->source = std::move(*fresh);
    made->reloads = old.reloads + 1;
    made->lines = old.lines;
    made->log_tokens = old.log_tokens;
    made->log_filled = old.log_filled;
    made->log_skipped = old.log_skipped;
    keyed.push_back(made.get());
    if (old.category >= 0) {
        if (allowance.size() <= static_cast<std::size_t>(old.category)) allowance.resize(static_cast<std::size_t>(old.category) + 1, 0);
        allowance[static_cast<std::size_t>(old.category)] = old.thread ? lua_totalbytes(main, old.category) : 0;
    }
    std::string failure;
    bool ok = start(*made, failure);
    if (ok && made->load != LUA_NOREF) {
        lua_State* t = made->thread;
        lua_getref(t, made->load);
        lua_getref(t, saved); // nil: no MOD.Save, or it gave nothing
        if (!call(*made, t, 1, 0, limits.call_ops, error)) {
            report_error(*made, error);
            failure = trf("MOD.Load: %s", first_line(error).c_str());
            ok = false;
        }
    }
    lua_unref(main, saved);
    if (!ok) {
        // What the new version wrote and its error stay with the old one (the window).
        old.lines = made->lines;
        old.log_tokens = made->log_tokens;
        old.log_filled = made->log_filled;
        old.log_skipped = made->log_skipped;
        for (const auto& e : made->errors) old.errors.push_back(e);
        while (old.errors.size() > 32) old.errors.erase(old.errors.begin());
        old.error_count += made->error_count;
        retire(*made);
        retired.push_back(std::move(made));
        lua_gc(main, LUA_GCCOLLECT, 0);
        why = failure;
        return nullptr;
    }
    return made;
}

void ModHost::Impl::account(Mod& mod, const bool frame) {
    mod.last_ops = std::exchange(mod.tick_ops, 0);
    mod.last_ms = mod.tick_ms;
    mod.window_ms += mod.tick_ms;
    ++mod.window_count;
    mod.tick_ms = 0.0;
    const auto now = Clock::now();
    if (std::chrono::duration<double>(now - mod.window_start).count() < limits.average_window) return;
    mod.average_ms = mod.window_count ? mod.window_ms / static_cast<double>(mod.window_count) : 0.0;
    mod.window_ms = 0.0;
    mod.window_count = 0;
    mod.window_start = now;
    if (mod.state != ModState::running) return;
    const double limit = frame ? limits.frame_average_ms : limits.tick_average_ms;
    if (mod.average_ms <= limit) {
        mod.warned_average = false;
        if (mod.throttled && mod.average_ms <= limit / 2.0) {
            mod.throttled = false;
            note(mod, LogLevel::info, tr("its timers and time.Frame every frame again"));
        }
        return;
    }
    if (!mod.warned_average) {
        mod.warned_average = true;
        note(mod, LogLevel::warning,
             frame ? trf("%.1f ms of the processor a frame on average (the limit %.1f ms)", mod.average_ms, limit)
                   : trf("%.1f ms of the processor a tick on average (the limit %.1f ms)", mod.average_ms, limit));
        return;
    }
    if (frame) {
        if (!mod.throttled) {
            mod.throttled = true;
            note(mod, LogLevel::warning, trf("%.1f ms of the processor a frame on average: its timers and time.Frame every other frame", mod.average_ms));
            return;
        }
        // Over the limit every other frame too: paused (the player resumes it).
        const auto why = trf("%.1f ms of the processor a frame on average every other frame too, paused", mod.average_ms);
        mod.state = ModState::paused;
        mod.why = why;
        note(mod, LogLevel::warning, why);
        return;
    }
    const auto why = trf("%.1f ms of the processor a tick on average, paused", mod.average_ms);
    mod.state = ModState::paused;
    mod.why = why;
    note(mod, LogLevel::warning, why);
}

void ModHost::Impl::run_timers(const bool frame) {
    const double now = current.now;
    struct Due {
        std::size_t order; // its mod's place in the load order
        std::size_t mod;   // its version's key
        double due;
        std::uint64_t id;
    };
    std::vector<Due> due;
    for (const auto& [id, t] : timers) {
        if (t.due <= now) due.push_back({order(t.mod), t.mod, t.due, id});
    }
    std::sort(due.begin(), due.end(), [](const Due& a, const Due& b) {
        if (a.order != b.order) return a.order < b.order;
        if (a.due != b.due) return a.due < b.due;
        return a.id < b.id;
    });
    for (const auto& d : due) {
        const auto it = timers.find(d.id);
        if (it == timers.end()) continue; // cancelled by one before it
        auto& mod = by_key(d.mod);
        if (mod.state != ModState::running || mod.retired) continue;
        if (frame && mod.throttled && frames % 2 == 1) continue;
        if (!frame && mod.tick_ops > limits.tick_most_ops) {
            if (!mod.over_tick) {
                mod.over_tick = true;
                const auto now_real = Clock::now();
                if (now_real - mod.over_told > std::chrono::seconds(10)) {
                    mod.over_told = now_real;
                    note(mod, LogLevel::warning, trf("over %llu operations this tick: its other timers wait for the next tick", static_cast<unsigned long long>(limits.tick_most_ops)));
                }
            }
            continue;
        }
        auto& t = it->second;
        const int function = t.function;
        const bool once = t.period < 0.0;
        if (once) {
            timers.erase(it);
            if (mod.timer_count > 0) --mod.timer_count;
        } else {
            t.due += t.period;
            if (t.due <= now) t.due = now + t.period; // never twice in a tick to catch up
        }
        lua_getref(mod.thread, function);
        if (once) lua_unref(main, function);
        std::string error;
        if (!call(mod, mod.thread, 0, 0, limits.call_ops, error)) report_error(mod, error);
    }
}

// --- ModHost -----------------------------------------------------------------

ModHost::ModHost(const Side side, const Limits limits) : impl_(std::make_unique<Impl>(side, limits)) {
    auto& i = *impl_;
    i.host = this;
    lua_State* l = lua_newstate(allocate, &i);
    script::prepare_native(l);
    auto* callbacks = lua_callbacks(l);
    callbacks->userdata = &i;
    callbacks->interrupt = interrupt;
    callbacks->debugbreak = debug_break;
    callbacks->useratom = user_atom;
    callbacks->userthread = user_thread;
    luaL_openlibs(l);
    // No getfenv/setfenv (the user, 2026-12-18): a mod reaches no other
    // code's environment, and Luau keeps its fast globals.
    lua_pushnil(l);
    lua_setglobal(l, "getfenv");
    lua_pushnil(l);
    lua_setglobal(l, "setfenv");
    // SERVER, CLIENT (Garry's Mod's), Vector, Location, IsValid; the
    // userdata kinds' metatables.
    lua_pushboolean(l, side == Side::server);
    lua_setglobal(l, "SERVER");
    lua_pushboolean(l, side == Side::client);
    lua_setglobal(l, "CLIENT");
    lua_pushcfunction(l, mod_print, "print");
    lua_setglobal(l, "print");
    lua_pushcfunction(l, traceback, "traceback");
    i.traceback_ref = lua_ref(l, -1);
    lua_pop(l, 1);
    open_values(l);
    open_library(l);
    // MOD.
    lua_createtable(l, 0, 5);
    lua_pushcfunction(l, mod_info_index, "MOD.__index");
    lua_setfield(l, -2, "__index");
    lua_pushcfunction(l, mod_info_newindex, "MOD.__newindex");
    lua_setfield(l, -2, "__newindex");
    lua_pushcfunction(l, mod_info_tostring, "MOD.__tostring");
    lua_setfield(l, -2, "__tostring");
    lua_pushstring(l, "ModInfo");
    lua_setfield(l, -2, "__type");
    lua_pushstring(l, "locked");
    lua_setfield(l, -2, "__metatable");
    lua_setreadonly(l, -1, true);
    lua_setuserdatametatable(l, tag_mod_info);
    luaL_sandbox(l);
    i.main = l;
    i.step_event = i.new_event("time.Step", EventSide::server);
    i.frame_event = i.new_event("time.Frame", EventSide::client);
    i.pause_event = i.new_event("time.PauseChanged", EventSide::both);
    // The scene's components: components.Types() lists them from the start.
    scene::Registry registry;
    scene::register_scene_components(registry);
    for (const auto* type : registry.types()) {
        if (!scene::editor_only(*type)) add_type(*type);
    }
    // Stage 2's handle kinds and net's state.
    open_world(i);
    open_net(i);
    open_view(i);
    open_anim(i);
    open_objects(i);
    open_native(i);
}

ModHost::~ModHost() {
    unload();
    native_close_all(*impl_);
    if (impl_->main) lua_close(impl_->main);
}

Side ModHost::side() const noexcept { return impl_->side; }

lua_State* ModHost::state() const noexcept { return impl_->main; }

void ModHost::set_log(std::function<void(LogLevel, const std::string&)> log) { impl_->log = std::move(log); }

void ModHost::add_type(const reflect::TypeInfo& type, std::string name) {
    if (name.empty()) name = type.name;
    auto& types = impl_->types;
    std::erase_if(types, [&](const auto& t) { return t.first == name; });
    types.emplace_back(std::move(name), &type);
    std::sort(types.begin(), types.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
}

void ModHost::set_car_data_types(const reflect::TypeInfo& car, const reflect::TypeInfo& engine) {
    impl_->car_data_type = &car;
    impl_->engine_data_type = &engine;
    // They and the types they are made of, for components.Describe.
    std::vector<const reflect::TypeInfo*> seen;
    const auto walk = [&](const auto& self, const reflect::TypeInfo& type) -> void {
        if (std::find(seen.begin(), seen.end(), &type) != seen.end()) return;
        seen.push_back(&type);
        add_type(type);
        for (const auto& member : type.members) {
            const auto* item = &member.type;
            while (item->kind == reflect::Kind::list) item = item->element.get();
            if (item->kind == reflect::Kind::structure && item->structure) self(self, *item->structure);
        }
    };
    walk(walk, car);
    walk(walk, engine);
}

int ModHost::add_handle_kind(HandleKind kind) {
    auto& i = *impl_;
    const int index = static_cast<int>(i.kinds.size());
    if (tag_handle_first + index > tag_handle_last) return -1;
    i.kinds.push_back(std::move(kind));
    open_handles(i.main, i, index);
    return index;
}

void ModHost::add_module(std::string name, std::function<void(lua_State*)> open) { impl_->extra_modules[std::move(name)] = std::move(open); }

void ModHost::set_view(View* view) noexcept { impl_->view = view; }
void ModHost::set_forms(Forms* forms) noexcept { impl_->forms = forms; }
void ModHost::set_servers_mods(const bool on) noexcept { impl_->servers_mods = on; }

Limits servers_mods_limits(Limits limits) {
    limits.documents = std::max<std::size_t>(1, limits.documents / 2);
    limits.screens = std::max<std::size_t>(1, limits.screens / 2);
    limits.sounds = std::max<std::size_t>(1, limits.sounds / 2);
    limits.debug_shapes = std::max<std::size_t>(1, limits.debug_shapes / 2);
    limits.keys = std::max<std::size_t>(1, limits.keys / 2);
    limits.lights = std::max<std::size_t>(1, limits.lights / 2);
    limits.nodes = std::max<std::size_t>(1, limits.nodes / 2);
    limits.animators = std::max<std::size_t>(1, limits.animators / 2);
    limits.materials = std::max<std::size_t>(1, limits.materials / 2);
    limits.targets = std::max<std::size_t>(1, limits.targets / 2);
    // Post effects only from mods the player installed (docs/mods-api.md §6.11).
    limits.post_effects = 0;
    return limits;
}

void ModHost::load(std::vector<ModSource> mods, const Snapshot& world) {
    auto& i = *impl_;
    i.current = i.previous = world;
    for (auto& source : mods) {
        auto mod = std::make_unique<Mod>();
        mod->index = i.mods.size();
        mod->key = i.keyed.size();
        mod->category = static_cast<int>(std::min<std::size_t>(mod->index + 1, 255));
        mod->source = std::move(source);
        auto& m = *i.mods.emplace_back(std::move(mod));
        i.keyed.push_back(&m);
        std::string missing;
        for (const auto& [dependency, _] : m.source.manifest.dependencies) {
            const auto* d = i.find(dependency);
            if (!d || d->state == ModState::failed || !d->started) {
                missing = dependency;
                break;
            }
        }
        if (!missing.empty()) {
            m.state = ModState::failed;
            m.why = trf("its dependency %s did not load", missing.c_str());
            i.write(LogLevel::error, trf("mod %s is not loaded: %s", m.id().c_str(), m.why.c_str()));
            continue;
        }
        std::string permissions;
        for (const auto p : m.source.manifest.permissions) permissions += (permissions.empty() ? "" : ", ") + std::string(permission_label(p));
        i.write(LogLevel::info, trf("mod %s %s (%s, %s): %s; permissions: %s", m.id().c_str(), m.source.manifest.version.c_str(),
                                    m.source.manifest.name.c_str(), m.source.from.c_str(),
                                    i.side == Side::server ? tr("on the server") : tr("at the player"),
                                    permissions.empty() ? tr("none") : permissions.c_str()));
        if (std::string failure; !i.start(m, failure)) i.write(LogLevel::error, trf("mod %s is not loaded: %s", m.id().c_str(), failure.c_str()));
    }
    i.loaded = true;
    // The world as the mods found it: what changes from now on is their events.
    world_baseline(i);
}

void ModHost::unload() {
    auto& i = *impl_;
    if (!i.main) return;
    if (i.staging) {
        ReloadResult ignored;
        abort_reload(tr("unloaded"), ignored);
    }
    for (auto& mod : i.mods) {
        if (mod->state == ModState::failed || !mod->started) continue;
        i.fire(mod->unloading, [](lua_State*) { return 0; });
    }
    // What their Unloading wrote too: storage written and waited for.
    storage_write_all(i, true);
    for (auto& [_, event] : i.events) {
        for (auto& c : event.connections) lua_unref(i.main, c.function);
        event.connections.clear();
    }
    for (auto& [_, t] : i.timers) lua_unref(i.main, t.function);
    i.timers.clear();
    for (auto& mod : i.mods) mod->timer_count = mod->connection_count = 0;
    for (auto& r : i.commands) lua_unref(i.main, r.table);
    i.commands.clear();
    for (auto& mod : i.mods) {
        if (mod->state != ModState::failed) i.drop(*mod, ModState::failed, tr("unloaded"));
    }
    i.loaded = false;
}

void ModHost::slot(const Snapshot& world, const double dt) {
    auto& i = *impl_;
    i.previous = i.current;
    i.current = world;
    i.ledger = std::exchange(i.people, {});
    for (auto& mod : i.mods) {
        mod->commands_last = mod->commands_tick;
        mod->commands_tick = 0;
        mod->over_tick = false;
    }
    // (1) The events of the last tick: the world's (trains, track, players,
    // the weather: the world read anew, compared with the last one seen),
    // the commands finished (their Result read in the new world), the
    // pause, the settings.
    world_slot(i);
    i.fire_finished();
    if (i.previous.paused != world.paused) {
        const bool paused = world.paused;
        i.fire(i.pause_event, [paused](lua_State* l) {
            lua_pushboolean(l, paused);
            return 1;
        });
    }
    for (auto& mod : i.mods) {
        for (const auto& name : std::exchange(mod->settings_pending, {})) {
            i.fire(mod->settings_changed, [&name](lua_State* l) {
                lua_pushlstring(l, name.data(), name.size());
                return 1;
            });
        }
    }
    // (2) The players' net events and their forms' replies. While paused the rest stands.
    net_slot(i);
    view_slot(i);
    // The world's objects (stage 4): new components' Start, FieldChanged,
    // the destroyed ones' Destroying and Destroy.
    objects_events(i);
    if (!world.paused) {
        // (3) Timers due; (4) time.Step; (5) the components' Tick.
        i.run_timers(false);
        i.fire(i.step_event, [dt](lua_State* l) {
            lua_pushnumber(l, dt);
            return 1;
        }, true);
        objects_tick(i, dt);
    }
    for (auto& mod : i.mods) {
        if (mod->started && mod->state != ModState::failed) i.account(*mod, false);
    }
}

void ModHost::changed_by(std::string target, std::string who, Argument value) {
    impl_->people[std::move(target)] = {std::move(who), std::move(value)};
}

void ModHost::frame(const Snapshot& world, const double dt) {
    auto& i = *impl_;
    i.previous = i.current;
    i.current = world;
    ++i.frames;
    if (i.previous.paused != world.paused) {
        const bool paused = world.paused;
        i.fire(i.pause_event, [paused](lua_State* l) {
            lua_pushboolean(l, paused);
            return 1;
        });
    }
    for (auto& mod : i.mods) {
        for (const auto& name : std::exchange(mod->settings_pending, {})) {
            i.fire(mod->settings_changed, [&name](lua_State* l) {
                lua_pushlstring(l, name.data(), name.size());
                return 1;
            });
        }
    }
    // What changed in the world and what the server sent; the player's
    // clicks, closings and keys (stage 3).
    for (auto& mod : i.mods) {
        mod->commands_last = mod->commands_tick;
        mod->commands_tick = 0;
    }
    world_slot(i);
    i.fire_finished();
    net_slot(i);
    view_frame(i);
    anim_frame(i);
    // What the server sent of its objects; the new components' Start,
    // FieldChanged, the destroyed ones' Destroying and Destroy (stage 4).
    objects_events(i);
    // Timers in the game's time (they stand while it is paused); Frame and
    // the components' Tick every drawn frame.
    if (!world.paused) i.run_timers(true);
    i.fire(i.frame_event, [dt](lua_State* l) {
        lua_pushnumber(l, dt);
        return 1;
    }, true);
    objects_tick(i, dt);
    for (auto& mod : i.mods) {
        if (mod->started && mod->state != ModState::failed) i.account(*mod, true);
    }
}

std::vector<ModStatus> ModHost::status() const {
    const auto& i = *impl_;
    std::vector<ModStatus> out;
    for (const auto& mod : i.mods) {
        const auto& m = mod->source.manifest;
        ModStatus s{.id = m.id, .name = m.name, .version = m.version, .api = m.api, .from = mod->source.from, .permissions = m.permissions};
        s.state = mod->state;
        s.why = mod->why;
        s.average_ms = mod->average_ms;
        s.last_ms = mod->last_ms;
        s.last_ops = mod->last_ops;
        s.memory = mod->thread ? lua_totalbytes(i.main, mod->category) : 0;
        s.commands = mod->commands_last;
        for (const auto& [_, t] : i.timers) s.timers += t.mod == mod->key ? 1 : 0;
        for (const auto& [_, e] : i.events) {
            for (const auto& c : e.connections) s.connections += c.mod == mod->key ? 1 : 0;
        }
        s.error_count = mod->error_count;
        s.errors = mod->errors;
        s.debug = mod->debug;
        s.lines.assign(mod->lines.begin(), mod->lines.end());
        s.settings = m.settings;
        s.reloads = mod->reloads;
        s.reload_note = mod->reload_note;
        car_components_status(i, *mod, s);
        for (const auto& b : i.breakpoints) {
            if (b.mod == mod->id()) s.breakpoints.push_back(b);
        }
        out.push_back(std::move(s));
    }
    return out;
}

bool ModHost::pause(const std::string_view id, std::string reason) {
    auto* mod = impl_->find(id);
    if (!mod || mod->state != ModState::running) return false;
    mod->state = ModState::paused;
    mod->why = reason.empty() ? std::string(tr("paused by the admin")) : std::move(reason);
    impl_->note(*mod, LogLevel::info, mod->why);
    return true;
}

bool ModHost::resume(const std::string_view id) {
    auto* mod = impl_->find(id);
    if (!mod || mod->state != ModState::paused) return false;
    mod->state = ModState::running;
    mod->why.clear();
    mod->warned_average = false;
    mod->window_ms = 0.0;
    mod->window_count = 0;
    mod->window_start = Clock::now();
    impl_->note(*mod, LogLevel::info, tr("resumed"));
    return true;
}

bool ModHost::stage_reload(const std::string_view id, const bool keep_state, ReloadResult& result) {
    auto& i = *impl_;
    if (i.staging) abort_reload(tr("another reload began"), result);
    const auto* mod = i.find(id);
    if (!mod) {
        result.message = trf("mod %s is not among this side's mods", std::string(id).c_str());
        return false;
    }
    // The mod, then those depending on it in the load order (they hold its
    // files' values): one set, switched together or not at all.
    i.staging = true;
    i.staging_slots = {mod->index};
    std::set<std::string, std::less<>> changed{std::string(id)};
    for (std::size_t later = mod->index + 1; later < i.mods.size(); ++later) {
        const auto& m = *i.mods[later];
        const auto& dependencies = m.source.manifest.dependencies;
        if (std::none_of(dependencies.begin(), dependencies.end(), [&](const auto& d) { return changed.contains(d.first); })) continue;
        i.staging_slots.push_back(later);
        changed.insert(m.id());
    }
    for (const auto slot : i.staging_slots) {
        Mod& old = *i.mods[slot];
        std::string why;
        auto staged = i.stage_one(slot, keep_state, why);
        if (!staged) {
            const bool was_running = old.started && old.state != ModState::failed;
            old.reload_note = was_running ? trf("the new version did not load: %s; the old one runs", why.c_str())
                                          : trf("the new version did not load: %s", why.c_str());
            i.note(old, LogLevel::warning, old.reload_note);
            result.failed = old.id();
            result.why = why;
            result.message += (result.message.empty() ? "" : "\n") + trf("mod %s: %s", old.id().c_str(), old.reload_note.c_str());
            return false;
        }
        i.staged.push_back({slot, std::move(staged)});
    }
    return true;
}

void ModHost::commit_reload(ReloadResult& result) {
    auto& i = *impl_;
    if (!i.staging) return;
    // The old versions' Unloading, those depending last-loaded first: they
    // may still call what they depend on.
    for (auto it = i.staged.rbegin(); it != i.staged.rend(); ++it) {
        Mod& old = *i.mods[it->slot];
        if (old.started && old.state == ModState::running && !old.retired) i.fire(old.unloading, [](lua_State*) { return 0; });
    }
    // The switch: each old version let go, its new one in its place.
    for (auto& s : i.staged) {
        Mod& old = *i.mods[s.slot];
        // Its components to the new version's classes (stage 4) while the old code still runs.
        objects_mod_switched(i, old, *s.mod);
        i.retire(old);
        auto& fresh = *s.mod;
        fresh.reload_note = trf("version %s loaded (reload %zu)", fresh.source.manifest.version.c_str(), fresh.reloads);
        i.note(fresh, LogLevel::info, fresh.reload_note);
        result.reloaded.push_back(fresh.id());
        result.message += (result.message.empty() ? "" : "\n") + trf("mod %s: %s", fresh.id().c_str(), fresh.reload_note.c_str());
        i.retired.push_back(std::exchange(i.mods[s.slot], std::move(s.mod)));
    }
    result.ok = true;
    i.staged.clear();
    i.staging_slots.clear();
    i.staging = false;
    i.allowance.clear();
    world_baseline(i);
    lua_gc(i.main, LUA_GCCOLLECT, 0);
}

void ModHost::abort_reload(const std::string& why, ReloadResult& result) {
    auto& i = *impl_;
    if (!i.staging) return;
    // The versions made aside dropped; the old ones run on, told why.
    for (auto& s : i.staged) {
        Mod& old = *i.mods[s.slot];
        old.reload_note = trf("not reloaded: %s; the old version runs", why.c_str());
        i.note(old, LogLevel::warning, old.reload_note);
        result.message += (result.message.empty() ? "" : "\n") + trf("mod %s: %s", old.id().c_str(), old.reload_note.c_str());
        i.retire(*s.mod);
        i.retired.push_back(std::move(s.mod));
    }
    // Their files as they are now: the watch waits for the next change.
    for (const auto slot : i.staging_slots) {
        auto& old = *i.mods[slot];
        if (const auto now = script_stamp(old.source); now != 0) old.stamp = now;
    }
    result.ok = false;
    i.staged.clear();
    i.staging_slots.clear();
    i.staging = false;
    i.allowance.clear();
    lua_gc(i.main, LUA_GCCOLLECT, 0);
}

bool ModHost::has(const std::string_view id) const noexcept {
    return impl_->find(id) != nullptr;
}

void ModHost::files_seen(const std::string_view id) {
    auto& i = *impl_;
    const auto* mod = i.find(id);
    if (!mod) return;
    std::set<std::string, std::less<>> changed{std::string(id)};
    for (std::size_t slot = mod->index; slot < i.mods.size(); ++slot) {
        auto& m = *i.mods[slot];
        const auto& dependencies = m.source.manifest.dependencies;
        if (slot != mod->index && std::none_of(dependencies.begin(), dependencies.end(), [&](const auto& d) { return changed.contains(d.first); }))
            continue;
        changed.insert(m.id());
        if (const auto now = script_stamp(m.source); now != 0) m.stamp = now;
    }
}

ReloadResult reload_together(const std::vector<ModHost*>& hosts, const std::string_view id, const bool keep_state) {
    ReloadResult all;
    const auto merge = [&all](const ReloadResult& r) {
        if (!r.message.empty()) all.message += (all.message.empty() ? "" : "\n") + r.message;
        all.reloaded.insert(all.reloaded.end(), r.reloaded.begin(), r.reloaded.end());
    };
    std::vector<ModHost*> staged;
    std::string why;
    for (auto* host : hosts) {
        if (!host || !host->has(id)) continue;
        staged.push_back(host);
        ReloadResult r;
        if (host->stage_reload(id, keep_state, r)) continue;
        merge(r);
        all.failed = r.failed;
        all.why = r.why;
        why = host->side() == Side::server ? trf("on the server's side mod %s did not load: %s", r.failed.c_str(), r.why.c_str())
                                           : trf("on the players' side mod %s did not load: %s", r.failed.c_str(), r.why.c_str());
        break;
    }
    if (staged.empty()) {
        all.message = trf("mod %s is not among this side's mods", std::string(id).c_str());
        return all;
    }
    if (why.empty()) {
        for (auto* host : staged) {
            ReloadResult r;
            host->commit_reload(r);
            merge(r);
        }
        all.ok = true;
        return all;
    }
    for (auto* host : staged) {
        ReloadResult r;
        host->abort_reload(why, r);
        merge(r);
    }
    // The sides not tried: their files as they are, so the watch does not try again.
    for (auto* host : hosts) {
        if (host && std::find(staged.begin(), staged.end(), host) == staged.end()) host->files_seen(id);
    }
    return all;
}

ReloadResult ModHost::reload(const std::string_view id, const bool keep_state) {
    ReloadResult result;
    if (stage_reload(id, keep_state, result)) {
        commit_reload(result);
    } else {
        abort_reload(result.failed.empty() ? result.message : trf("mod %s did not load", result.failed.c_str()), result);
    }
    return result;
}

std::vector<std::string> ModHost::changed_on_disk() {
    std::vector<std::string> out;
    for (auto& mod : impl_->mods) {
        if (mod->stamp == 0) continue; // never started: its dependency's reload brings it
        if (const auto now = script_stamp(mod->source); now != 0 && now != mod->stamp) out.push_back(mod->id());
    }
    return out;
}

bool ModHost::set_setting(const std::string_view id, const std::string_view name, const core::json5::Value& value) {
    auto& i = *impl_;
    auto* mod = i.find(id);
    if (!mod) return false;
    auto& settings = mod->source.manifest.settings;
    const auto it = std::find_if(settings.begin(), settings.end(), [&](const Setting& s) { return s.name == name; });
    // The kind of its default, within its min and max.
    if (it == settings.end() || !it->fits(value)) return false;
    it->value = value;
    // Not running: kept for its next start (a reload).
    if (!mod->thread || mod->retired) return true;
    lua_unref(i.main, mod->settings);
    push_settings(mod->thread, mod->source.manifest);
    mod->settings = lua_ref(mod->thread, -1);
    lua_pop(mod->thread, 1);
    mod->settings_pending.push_back(pascal_case(name));
    return true;
}

bool ModHost::run(const std::string_view id, const std::string_view source, const std::string_view name, std::string& error) {
    auto& i = *impl_;
    auto* mod = i.find(id);
    if (!mod || !mod->thread || mod->state == ModState::failed) {
        error = trf("mod %s is not loaded", std::string(id).c_str());
        return false;
    }
    const std::string file(name);
    const auto chunk = script::compile(source, file, error, nullptr, 2);
    if (!chunk) return false;
    lua_State* t = mod->thread;
    push_file_environment(t, *mod, file);
    const std::string chunk_name = "=" + file;
    const bool loaded = luau_load(t, chunk_name.c_str(), chunk->bytecode.data(), chunk->bytecode.size(), -1) == 0;
    lua_remove(t, -2);
    if (loaded) (void)script::compile_native(t);
    if (!loaded) {
        error = lua_isstring(t, -1) ? lua_tostring(t, -1) : file;
        lua_pop(t, 1);
        return false;
    }
    return i.call(*mod, t, 0, 0, i.limits.call_ops, error);
}

} // namespace openrts::mods
