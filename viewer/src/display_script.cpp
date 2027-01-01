// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "display_script.hpp"

#include <algorithm>
#include <chrono>

#include <lua.h>
#include <lualib.h>
#include <openrts/script/luau.hpp>

namespace openrts::viewer {
namespace {

using formats::CanvasCommand;
using formats::CanvasOp;

// What the surface functions draw into, the drawing's frame.
struct State {
    std::vector<CanvasCommand>* out = nullptr;
    const DisplayScriptFrame* frame = nullptr;
    CanvasFont font;
    float text_x = 0.0f, text_y = 0.0f;
    std::size_t dropped = 0;
};

[[nodiscard]] State& state_of(lua_State* l) { return *static_cast<State*>(lua_tolightuserdata(l, lua_upvalueindex(1))); }

void emit(State& s, const CanvasOp op, std::initializer_list<float> values, std::string text = {}) {
    if (!s.out) return;
    if (s.out->size() >= formats::canvas_max_commands) {
        ++s.dropped;
        return;
    }
    if (text.size() > formats::canvas_max_text) {
        // Cut at a letter's start (UTF-8).
        std::size_t at = formats::canvas_max_text;
        while (at > 0 && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80) --at;
        text.resize(at);
    }
    s.out->push_back({.op = op, .values = std::vector<float>(values), .text = std::move(text)});
}

[[nodiscard]] float number_at(lua_State* l, const int at) { return static_cast<float>(luaL_checknumber(l, at)); }
[[nodiscard]] float number_or(lua_State* l, const int at, const double fallback) { return static_cast<float>(luaL_optnumber(l, at, fallback)); }

// A colour as numbers (r, g, b[, a]) or as Garry's Mod's Color table.
void read_colour(lua_State* l, float (&rgba)[4]) {
    if (lua_istable(l, 1)) {
        const char* keys[4] = {"r", "g", "b", "a"};
        for (int i = 0; i < 4; ++i) {
            lua_getfield(l, 1, keys[i]);
            rgba[i] = lua_isnumber(l, -1) ? static_cast<float>(lua_tonumber(l, -1)) : 255.0f;
            lua_pop(l, 1);
        }
        return;
    }
    rgba[0] = number_at(l, 1);
    rgba[1] = number_at(l, 2);
    rgba[2] = number_at(l, 3);
    rgba[3] = number_or(l, 4, 255.0);
}

int set_draw_color(lua_State* l) {
    float c[4];
    read_colour(l, c);
    emit(state_of(l), CanvasOp::draw_color, {c[0], c[1], c[2], c[3]});
    return 0;
}

int set_text_color(lua_State* l) {
    float c[4];
    read_colour(l, c);
    emit(state_of(l), CanvasOp::text_color, {c[0], c[1], c[2], c[3]});
    return 0;
}

int draw_rect(lua_State* l) {
    const float x = number_at(l, 1), y = number_at(l, 2), w = number_at(l, 3), h = number_at(l, 4);
    emit(state_of(l), CanvasOp::rect, {x, y, w, h});
    return 0;
}

int draw_outlined_rect(lua_State* l) {
    const float x = number_at(l, 1), y = number_at(l, 2), w = number_at(l, 3), h = number_at(l, 4), t = number_or(l, 5, 1.0);
    emit(state_of(l), CanvasOp::outlined_rect, {x, y, w, h, t});
    return 0;
}

int draw_line(lua_State* l) {
    const float x0 = number_at(l, 1), y0 = number_at(l, 2), x1 = number_at(l, 3), y1 = number_at(l, 4), w = number_or(l, 5, 1.0);
    emit(state_of(l), CanvasOp::line, {x0, y0, x1, y1, w});
    return 0;
}

// {{x =, y =, u =, v =}, ...}, as Garry's Mod's.
int draw_poly(lua_State* l) {
    luaL_checktype(l, 1, LUA_TTABLE);
    float points[formats::canvas_max_points * 4];
    const int count = (std::min)(lua_objlen(l, 1), static_cast<int>(formats::canvas_max_points));
    for (int i = 0; i < count; ++i) {
        lua_rawgeti(l, 1, i + 1);
        const char* keys[4] = {"x", "y", "u", "v"};
        for (int k = 0; k < 4; ++k) {
            float value = 0.0f;
            if (lua_istable(l, -1)) {
                lua_getfield(l, -1, keys[k]);
                if (lua_isnumber(l, -1)) value = static_cast<float>(lua_tonumber(l, -1));
                lua_pop(l, 1);
            }
            points[i * 4 + k] = value;
        }
        lua_pop(l, 1);
    }
    if (count < 3) return 0;
    auto& s = state_of(l);
    if (!s.out) return 0;
    if (s.out->size() >= formats::canvas_max_commands) {
        ++s.dropped;
        return 0;
    }
    s.out->push_back({.op = CanvasOp::poly, .values = std::vector<float>(points, points + count * 4)});
    return 0;
}

int draw_circle(lua_State* l) {
    const float x = number_at(l, 1), y = number_at(l, 2), r = number_at(l, 3), t = number_or(l, 4, 1.0);
    emit(state_of(l), CanvasOp::circle, {x, y, r, (std::max)(t, 0.001f)});
    return 0;
}

int draw_filled_circle(lua_State* l) {
    const float x = number_at(l, 1), y = number_at(l, 2), r = number_at(l, 3);
    emit(state_of(l), CanvasOp::circle, {x, y, r, 0.0f});
    return 0;
}

int set_font(lua_State* l) {
    std::size_t length = 0;
    const char* family = luaL_checklstring(l, 1, &length);
    const float size = std::clamp(number_or(l, 2, 16.0), 4.0f, 512.0f);
    const bool bold = lua_toboolean(l, 3) != 0, italic = lua_toboolean(l, 4) != 0;
    auto& s = state_of(l);
    s.font = {.family = std::string(family, length), .size = size, .bold = bold, .italic = italic};
    emit(s, CanvasOp::font, {size, bold ? 1.0f : 0.0f, italic ? 1.0f : 0.0f}, s.font.family);
    return 0;
}

int set_text_pos(lua_State* l) {
    const float x = number_at(l, 1), y = number_at(l, 2);
    auto& s = state_of(l);
    s.text_x = x;
    s.text_y = y;
    emit(s, CanvasOp::text_pos, {x, y});
    return 0;
}

int get_text_pos(lua_State* l) {
    const auto& s = state_of(l);
    lua_pushnumber(l, s.text_x);
    lua_pushnumber(l, s.text_y);
    return 2;
}

[[nodiscard]] std::pair<float, float> measure(const State& s, const std::string_view text) {
    if (!s.frame || !s.frame->measure) return {static_cast<float>(text.size()) * s.font.size * 0.5f, s.font.size * 1.2f};
    return s.frame->measure(s.font, text);
}

int draw_text(lua_State* l) {
    std::size_t length = 0;
    const char* text = luaL_checklstring(l, 1, &length);
    const int align = std::clamp(luaL_optinteger(l, 2, 0), 0, 2);
    auto& s = state_of(l);
    const std::string line(text, length);
    if (align == 0) s.text_x += measure(s, line).first;
    emit(s, CanvasOp::text, {static_cast<float>(align)}, line);
    return 0;
}

int get_text_size(lua_State* l) {
    std::size_t length = 0;
    const char* text = luaL_checklstring(l, 1, &length);
    const auto size = measure(state_of(l), std::string_view(text, length));
    lua_pushnumber(l, size.first);
    lua_pushnumber(l, size.second);
    return 2;
}

int set_material(lua_State* l) {
    std::size_t length = 0;
    const char* path = luaL_checklstring(l, 1, &length);
    emit(state_of(l), CanvasOp::material, {}, std::string(path, length));
    return 0;
}

int no_texture(lua_State* l) {
    emit(state_of(l), CanvasOp::material, {});
    return 0;
}

int draw_textured_rect(lua_State* l) {
    const float x = number_at(l, 1), y = number_at(l, 2), w = number_at(l, 3), h = number_at(l, 4);
    emit(state_of(l), CanvasOp::textured_rect, {x, y, w, h});
    return 0;
}

int draw_textured_rect_uv(lua_State* l) {
    float n[8];
    for (int i = 0; i < 8; ++i) n[i] = number_at(l, i + 1);
    emit(state_of(l), CanvasOp::textured_rect_uv, {n[0], n[1], n[2], n[3], n[4], n[5], n[6], n[7]});
    return 0;
}

int draw_textured_rect_rotated(lua_State* l) {
    float n[5];
    for (int i = 0; i < 5; ++i) n[i] = number_at(l, i + 1);
    emit(state_of(l), CanvasOp::textured_rect_rotated, {n[0], n[1], n[2], n[3], n[4]});
    return 0;
}

int set_scissor(lua_State* l) {
    if (lua_gettop(l) == 0 || lua_isnil(l, 1)) {
        emit(state_of(l), CanvasOp::scissor, {});
        return 0;
    }
    const float x = number_at(l, 1), y = number_at(l, 2), w = number_at(l, 3), h = number_at(l, 4);
    emit(state_of(l), CanvasOp::scissor, {x, y, w, h});
    return 0;
}

int cur_time(lua_State* l) {
    const auto& s = state_of(l);
    lua_pushnumber(l, s.frame ? s.frame->time : 0.0);
    return 1;
}

void push_value(lua_State* l, const ScriptValue& value) {
    switch (value.kind) {
    case ScriptValue::Kind::number: lua_pushnumber(l, value.number); break;
    case ScriptValue::Kind::text: lua_pushlstring(l, value.text.data(), value.text.size()); break;
    case ScriptValue::Kind::boolean: lua_pushboolean(l, value.boolean ? 1 : 0); break;
    case ScriptValue::Kind::none: lua_pushnil(l); break;
    }
}

// display:Get(name)
int display_get(lua_State* l) {
    std::size_t length = 0;
    const char* name = luaL_checklstring(l, 2, &length);
    const auto& s = state_of(l);
    if (!s.frame || !s.frame->get) {
        lua_pushnil(l);
        return 1;
    }
    push_value(l, s.frame->get(std::string(name, length)));
    return 1;
}

// display:Set(name, value)
int display_set(lua_State* l) {
    std::size_t length = 0;
    const char* name = luaL_checklstring(l, 2, &length);
    ScriptValue value;
    if (lua_isboolean(l, 3)) {
        value.kind = ScriptValue::Kind::boolean;
        value.boolean = lua_toboolean(l, 3) != 0;
    } else if (lua_type(l, 3) == LUA_TNUMBER) {
        value.kind = ScriptValue::Kind::number;
        value.number = lua_tonumber(l, 3);
    } else if (lua_type(l, 3) == LUA_TSTRING) {
        std::size_t text_length = 0;
        const char* text = lua_tolstring(l, 3, &text_length);
        value.kind = ScriptValue::Kind::text;
        value.text.assign(text, (std::min)(text_length, formats::canvas_max_text));
    } else {
        luaL_argerror(l, 3, "a number, a string or a boolean");
    }
    const auto& s = state_of(l);
    if (s.frame && s.frame->set) s.frame->set(std::string(name, length), value);
    return 0;
}

struct Function {
    const char* name;
    lua_CFunction function;
};

constexpr Function surface_functions[] = {
    {"SetDrawColor", set_draw_color},
    {"SetTextColor", set_text_color},
    {"DrawRect", draw_rect},
    {"DrawOutlinedRect", draw_outlined_rect},
    {"DrawLine", draw_line},
    {"DrawPoly", draw_poly},
    {"DrawCircle", draw_circle},
    {"DrawFilledCircle", draw_filled_circle},
    {"SetFont", set_font},
    {"SetTextPos", set_text_pos},
    {"GetTextPos", get_text_pos},
    {"DrawText", draw_text},
    {"GetTextSize", get_text_size},
    {"SetMaterial", set_material},
    {"NoTexture", no_texture},
    {"DrawTexturedRect", draw_textured_rect},
    {"DrawTexturedRectUV", draw_textured_rect_uv},
    {"DrawTexturedRectRotated", draw_textured_rect_rotated},
    {"SetScissor", set_scissor},
};

} // namespace

struct DisplayScript::Impl {
    script::Vm vm{script::Kind::display};
    State state;
    int display_ref = 0;
};

DisplayScript::DisplayScript() : impl_(std::make_unique<Impl>()) {}

DisplayScript::~DisplayScript() = default;

std::size_t DisplayScript::dropped() const noexcept { return impl_->state.dropped; }

std::unique_ptr<DisplayScript> DisplayScript::load(const std::string_view source, std::string name, std::string& error) {
    auto chunk = script::compile(source, name, error);
    if (!chunk) return nullptr;
    std::unique_ptr<DisplayScript> result(new DisplayScript());
    auto& impl = *result->impl_;
    if (!impl.vm.ok()) {
        error = name + ": no Luau state";
        return nullptr;
    }
    lua_State* t = impl.vm.thread();
    State* state = &impl.state;
    // The script's globals: surface, CurTime, the text's alignments.
    lua_createtable(t, 0, static_cast<int>(std::size(surface_functions)));
    for (const auto& f : surface_functions) {
        lua_pushlightuserdata(t, state);
        lua_pushcclosure(t, f.function, f.name, 1);
        lua_setfield(t, -2, f.name);
    }
    lua_setglobal(t, "surface");
    lua_pushlightuserdata(t, state);
    lua_pushcclosure(t, cur_time, "CurTime", 1);
    lua_setglobal(t, "CurTime");
    const std::pair<const char*, int> aligns[] = {{"TEXT_ALIGN_LEFT", 0}, {"TEXT_ALIGN_CENTER", 1}, {"TEXT_ALIGN_RIGHT", 2}};
    for (const auto& [align, value] : aligns) {
        lua_pushinteger(t, value);
        lua_setglobal(t, align);
    }
    // The display Draw is given: its size, name, place, Get and Set.
    lua_createtable(t, 0, 6);
    lua_pushlightuserdata(t, state);
    lua_pushcclosure(t, display_get, "Get", 1);
    lua_setfield(t, -2, "Get");
    lua_pushlightuserdata(t, state);
    lua_pushcclosure(t, display_set, "Set", 1);
    lua_setfield(t, -2, "Set");
    impl.display_ref = lua_ref(t, -1);
    lua_pop(t, 1);
    if (!impl.vm.run(*chunk, error)) return nullptr;
    lua_getglobal(t, "Draw");
    const bool has_draw = lua_isfunction(t, -1);
    lua_pop(t, 1);
    if (!has_draw) {
        error = name + ": no function Draw(display)";
        return nullptr;
    }
    return result;
}

bool DisplayScript::draw(const DisplayScriptFrame& frame, std::vector<CanvasCommand>& out, std::string& error) {
    auto& impl = *impl_;
    out.clear();
    impl.state.out = &out;
    impl.state.frame = &frame;
    impl.state.font = {};
    impl.state.text_x = impl.state.text_y = 0.0f;
    impl.state.dropped = 0;
    lua_State* t = impl.vm.thread();
    lua_getglobal(t, "Draw");
    lua_getref(t, impl.display_ref);
    lua_pushnumber(t, frame.width);
    lua_setfield(t, -2, "Width");
    lua_pushnumber(t, frame.height);
    lua_setfield(t, -2, "Height");
    lua_pushlstring(t, frame.name.data(), frame.name.size());
    lua_setfield(t, -2, "Name");
    lua_pushnumber(t, frame.car);
    lua_setfield(t, -2, "Car");
    const bool ok = impl.vm.call(1, 0, error);
    impl.state.out = nullptr;
    impl.state.frame = nullptr;
    return ok;
}

bool DisplayScript::event(const DisplayScriptFrame& frame, const std::string& name, const std::string& value, std::string& error) {
    auto& impl = *impl_;
    lua_State* t = impl.vm.thread();
    lua_getglobal(t, "Event");
    if (!lua_isfunction(t, -1)) {
        lua_pop(t, 1);
        return true;
    }
    impl.state.out = nullptr; // nothing drawn from here
    impl.state.frame = &frame;
    lua_getref(t, impl.display_ref);
    lua_pushlstring(t, name.data(), name.size());
    lua_pushlstring(t, value.data(), value.size());
    const bool ok = impl.vm.call(3, 0, error);
    impl.state.frame = nullptr;
    return ok;
}

} // namespace openrts::viewer
