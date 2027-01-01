// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Stage 6 of the mods' API (docs/mods-api.md §1.14): the debugger. A
// breakpoint at a line of a mod's file never stops the game: each pass
// records the stack and the innermost frame's locals there (a snapshot) and
// the mod runs on. Luau's own breakpoints (lua_breakpoint) are set in every
// chunk the mod has loaded of that file, and in those it loads later; its
// debugbreak callback takes the snapshot. One request (command) gives all
// of it to an MCP tool or the server's console as JSON5.

#include "host_internal.hpp"

#include <algorithm>
#include <cstdio>

#include <openrts/core/json5.hpp>
#include <openrts/script/luau.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::mods {

using ui::tr;
using ui::trf;
namespace json5 = core::json5;

namespace {

constexpr std::size_t breakpoints_most = 64;
constexpr int frames_most = 12;
constexpr int locals_most = 48;
constexpr std::size_t value_most = 120;

std::string folded_path(std::string_view file) {
    std::string out = core::fold_case(file);
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
}

// A value as a line, without running any of the mod's code (no __tostring).
std::string value_text(lua_State* l, const int index) {
    char buffer[96];
    switch (lua_type(l, index)) {
    case LUA_TNIL: return "nil";
    case LUA_TBOOLEAN: return lua_toboolean(l, index) ? "true" : "false";
    case LUA_TNUMBER:
        std::snprintf(buffer, sizeof buffer, "%.14g", lua_tonumber(l, index));
        return buffer;
    case LUA_TVECTOR: {
        const float* v = lua_tovector(l, index);
        std::snprintf(buffer, sizeof buffer, "Vector(%g, %g, %g)", v[0], v[1], v[2]);
        return buffer;
    }
    case LUA_TSTRING: {
        std::size_t length = 0;
        const char* s = lua_tolstring(l, index, &length);
        std::string text(s, (std::min)(length, value_most));
        return "\"" + text + (length > value_most ? "…\"" : "\"");
    }
    case LUA_TTABLE:
        std::snprintf(buffer, sizeof buffer, "table (%d in its list)", lua_objlen(l, index));
        return buffer;
    default: return luaL_typename(l, index);
    }
}

ModHost::Breakpoint* find_breakpoint(ModHost::Impl& impl, const std::string_view mod, const std::string_view file, const int line) {
    for (auto& b : impl.breakpoints) {
        if (b.mod == mod && b.file == file && b.line == line) return &b;
    }
    return nullptr;
}

// Sets or clears a line in one chunk: the line Luau took, -1 none.
int mark(lua_State* l, const int ref, const int line, const bool on) {
    lua_getref(l, ref);
    const int got = lua_isLfunction(l, -1) ? lua_breakpoint(l, -1, line, on ? 1 : 0) : -1;
    lua_pop(l, 1);
    return got;
}

json5::Value text_value(const std::string_view s) {
    json5::Value v{.kind = json5::Kind::string};
    v.string.assign(s);
    return v;
}

json5::Value number_value(const double n) {
    json5::Value v{.kind = json5::Kind::number};
    v.number = n;
    return v;
}

json5::Value bool_value(const bool b) {
    json5::Value v{.kind = json5::Kind::boolean};
    v.boolean = b;
    return v;
}

json5::Value breakpoint_value(const ModHost::Breakpoint& b) {
    json5::Value v{.kind = json5::Kind::object};
    v.members.emplace_back("mod", text_value(b.mod));
    v.members.emplace_back("file", text_value(b.file));
    v.members.emplace_back("line", number_value(b.line));
    v.members.emplace_back("asked", number_value(b.asked));
    v.members.emplace_back("hits", number_value(static_cast<double>(b.hits)));
    if (b.hits > 0) {
        json5::Value stack{.kind = json5::Kind::array};
        for (const auto& frame : b.stack) stack.items.push_back(text_value(frame));
        v.members.emplace_back("stack", std::move(stack));
        json5::Value locals{.kind = json5::Kind::object};
        for (const auto& [name, value] : b.locals) locals.members.emplace_back(name, text_value(value));
        v.members.emplace_back("locals", std::move(locals));
    }
    return v;
}

std::string answer(json5::Value v) {
    return json5::write(v);
}

std::string refusal(const std::string& why) {
    json5::Value v{.kind = json5::Kind::object};
    v.members.emplace_back("ok", bool_value(false));
    v.members.emplace_back("error", text_value(why));
    return answer(std::move(v));
}

} // namespace

void chunk_loaded(ModHost::Impl& impl, Mod& mod, lua_State* l, const std::string_view file) {
    if (!lua_isLfunction(l, -1)) return;
    // Native code first, breakpoints after: a function given one goes back to the interpreter.
    (void)script::compile_native(l);
    lua_pushvalue(l, -1);
    const int ref = lua_ref(l, -1);
    lua_pop(l, 1);
    const auto key = folded_path(file);
    mod.chunks.emplace_back(key, ref);
    for (auto& b : impl.breakpoints) {
        if (b.mod == mod.id() && b.file == key) (void)mark(l, ref, b.asked, true);
    }
}

void chunks_gone(ModHost::Impl& impl, Mod& mod) {
    for (const auto& [_, ref] : mod.chunks) lua_unref(impl.main, ref);
    mod.chunks.clear();
}

// Luau's debugbreak: a breakpoint passed. Its snapshot, the mod running on.
void debug_break(lua_State* l, lua_Debug* /*ar*/) {
    auto& impl = impl_of(l);
    auto* mod = impl.mod_of(l);
    lua_Debug here{};
    if (!mod || !lua_getinfo(l, 0, "sl", &here)) return;
    std::string file = here.source ? here.source : "";
    if (!file.empty() && (file.front() == '=' || file.front() == '@')) file.erase(0, 1);
    auto* b = find_breakpoint(impl, mod->id(), folded_path(file), here.currentline);
    if (!b) return;
    ++b->hits;
    b->at = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    b->stack.clear();
    for (int level = 0; level < frames_most; ++level) {
        lua_Debug frame{};
        if (!lua_getinfo(l, level, "sln", &frame)) break;
        std::string where = frame.source ? frame.source : "?";
        if (!where.empty() && (where.front() == '=' || where.front() == '@')) where.erase(0, 1);
        b->stack.push_back(trf("%s:%d in %s", where.c_str(), frame.currentline, frame.name ? frame.name : "?"));
    }
    b->locals.clear();
    for (int n = 1; n <= locals_most; ++n) {
        const char* name = lua_getlocal(l, 0, n);
        if (!name) break;
        b->locals.emplace_back(name, value_text(l, -1));
        lua_pop(l, 1);
    }
}

std::optional<int> ModHost::set_breakpoint(const std::string_view id, const std::string_view file, const int line, std::string& error) {
    auto& i = *impl_;
    auto* mod = i.find(id);
    if (!mod || !mod->thread) {
        error = trf("mod %s is not loaded", std::string(id).c_str());
        return std::nullopt;
    }
    if (line < 1) {
        error = tr("a line from 1 expected");
        return std::nullopt;
    }
    const auto key = folded_path(file);
    if (find_breakpoint(i, mod->id(), key, line)) return line;
    if (i.breakpoints.size() >= breakpoints_most) {
        error = trf("at most %zu breakpoints", breakpoints_most);
        return std::nullopt;
    }
    int got = -1;
    for (const auto& [f, ref] : mod->chunks) {
        if (f == key) got = (std::max)(got, mark(mod->thread, ref, line, true));
    }
    bool known = false;
    for (const auto& [f, _] : mod->chunks) known = known || f == key;
    if (!known) {
        error = trf("mod %s has not loaded %s (its files are paths in the mod: \"server/main.luau\")", mod->id().c_str(), std::string(file).c_str());
        return std::nullopt;
    }
    if (got < 0) {
        error = trf("%s has no code at line %d or after it", std::string(file).c_str(), line);
        return std::nullopt;
    }
    // Luau takes the first line with code from the one asked.
    if (find_breakpoint(i, mod->id(), key, got)) return got;
    i.breakpoints.push_back({.mod = mod->id(), .file = key, .line = got, .asked = got});
    return got;
}

bool ModHost::clear_breakpoint(const std::string_view id, const std::string_view file, const int line) {
    auto& i = *impl_;
    const auto key = folded_path(file);
    bool any = false;
    for (auto it = i.breakpoints.begin(); it != i.breakpoints.end();) {
        if (it->mod != id || it->file != key || (line > 0 && it->line != line)) {
            ++it;
            continue;
        }
        if (auto* mod = i.find(it->mod); mod && mod->thread) {
            for (const auto& [f, ref] : mod->chunks) {
                if (f == key) (void)mark(mod->thread, ref, it->line, false);
            }
        }
        it = i.breakpoints.erase(it);
        any = true;
    }
    return any;
}

void ModHost::clear_breakpoints() {
    auto& i = *impl_;
    while (!i.breakpoints.empty()) {
        const auto b = i.breakpoints.front();
        if (!clear_breakpoint(b.mod, b.file, b.line)) i.breakpoints.erase(i.breakpoints.begin());
    }
}

std::vector<ModHost::Breakpoint> ModHost::breakpoints() const {
    return impl_->breakpoints;
}

std::string ModHost::command(const std::string_view request, const bool may_change) {
    const auto parsed = json5::parse(request);
    if (!parsed.ok() || parsed.value->kind != json5::Kind::object) return refusal(trf("a JSON5 object expected: %s", parsed.error.c_str()));
    const auto& r = *parsed.value;
    const auto text = [&r](const char* key) {
        const auto* v = r.find(key);
        return v && v->kind == json5::Kind::string ? v->string : std::string();
    };
    const auto number = [&r](const char* key) {
        const auto* v = r.find(key);
        return v && v->kind == json5::Kind::number ? static_cast<int>(v->number) : 0;
    };
    const auto what = text("command");
    json5::Value out{.kind = json5::Kind::object};
    out.members.emplace_back("ok", bool_value(true));
    if (what == "status") {
        json5::Value list{.kind = json5::Kind::array};
        for (const auto& s : status()) {
            json5::Value m{.kind = json5::Kind::object};
            m.members.emplace_back("id", text_value(s.id));
            m.members.emplace_back("version", text_value(s.version));
            m.members.emplace_back("state", text_value(s.state == ModState::running ? "running" : s.state == ModState::paused ? "paused" : "failed"));
            m.members.emplace_back("why", text_value(s.why));
            m.members.emplace_back("ms", number_value(s.average_ms));
            m.members.emplace_back("memory_kb", number_value(static_cast<double>(s.memory) / 1024.0));
            m.members.emplace_back("errors", number_value(static_cast<double>(s.error_count)));
            if (!s.errors.empty()) m.members.emplace_back("last_error", text_value(s.errors.back().text));
            list.items.push_back(std::move(m));
        }
        out.members.emplace_back("mods", std::move(list));
        return answer(std::move(out));
    }
    if (what == "breakpoints") {
        json5::Value list{.kind = json5::Kind::array};
        for (const auto& b : breakpoints()) list.items.push_back(breakpoint_value(b));
        out.members.emplace_back("breakpoints", std::move(list));
        return answer(std::move(out));
    }
    if (what == "break" || what == "unbreak" || what == "run") {
        if (!may_change) return refusal(tr("this side takes only status and breakpoints from here (read only)"));
    }
    if (what == "break") {
        std::string error;
        const auto line = set_breakpoint(text("mod"), text("file"), number("line"), error);
        if (!line) return refusal(error);
        out.members.emplace_back("line", number_value(*line));
        return answer(std::move(out));
    }
    if (what == "unbreak") {
        if (text("mod").empty()) clear_breakpoints();
        else if (!clear_breakpoint(text("mod"), text("file"), number("line"))) return refusal(tr("no such breakpoint"));
        return answer(std::move(out));
    }
    if (what == "run") {
        std::string error;
        if (!run(text("mod"), text("code"), "debugger", error)) return refusal(error);
        return answer(std::move(out));
    }
    return refusal(tr("a command expected: status, breakpoints, break, unbreak or run"));
}

} // namespace openrts::mods
