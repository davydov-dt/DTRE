// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Stage 3 (docs/mods-api.md §6.10 - §6.13): what a player's mods show,
// play and listen to, and the server's forms. The documents (ui.Open,
// ui.Screen) and forms (ui.ShowTo) are handles with a data model: a Luau
// table the mod writes (doc.Model.X = v), each member sent to the view (or,
// a form's, to the player at the tick's outputs); the player's clicks come
// back as their handlers' calls. Sounds, keys and the debug drawing go to
// the View the game gives (viewer/src/mod_ui.cpp); the forms to the
// server's Forms (server/src/forms.cpp). Each mod's are held to its limits
// (§1.6) and closed when it is dropped.

#include "host_internal.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iterator>
#include <map>
#include <set>
#include <tuple>
#include <utility>

#include <glm/gtc/quaternion.hpp>

#include <openrts/core/hash.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/mods/shaders.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::mods {

using ui::tr;
using ui::trf;

namespace {

enum class DocKind : std::uint8_t { document, screen, form, target };

// The most a document's text, a model's member and a form's model may be.
constexpr std::size_t document_most = 256u << 10;
constexpr std::size_t member_most = 256u << 10;

} // namespace

struct ViewState {
    int document = -1, screen = -1, form = -1, element = -1, sound = -1, binding = -1, light = -1;
    int node = -1, car_visual = -1, post = -1, target = -1;
    // A Draw running: its list, the commands over the limit, its image's size.
    std::vector<formats::CanvasCommand>* drawing = nullptr;
    std::size_t drawing_dropped = 0;
    std::uint32_t drawing_width = 0, drawing_height = 0;
    int surface = LUA_NOREF; // the table Draw's functions get
    // A target's place: over an image of a car's model or a world object's.
    struct Place {
        std::uint64_t car{}, object{};
        std::string surface;
        bool operator==(const Place&) const = default;
    };
    struct Doc {
        DocKind kind = DocKind::document;
        std::size_t mod{};          // its version's key
        std::uint64_t view{};       // the view's id; a form's: its number
        std::uint64_t player{};     // a form's
        std::uint64_t car{};        // a screen's
        std::string name;           // a screen's, a target's
        std::uint32_t width{}, height{}; // a target's, px
        std::vector<Place> places;  // a target's
        std::string path;
        bool visible = true;
        int cache = LUA_NOREF;      // the model as the mod set it
        int proxy = LUA_NOREF;      // doc.Model
        std::map<std::string, std::uint64_t> handlers; // doc:On's events by name
        std::uint64_t on_event{}, closed{};            // a form's events
        core::json5::Value pending{.kind = core::json5::Kind::object}; // a form's members changed this tick
    };
    std::map<std::uint64_t, Doc> docs;              // by handle id
    std::map<std::uint64_t, std::uint64_t> by_view; // the view's id → handle id
    std::map<std::uint64_t, std::uint64_t> by_form; // a form's number → handle id
    struct Element {
        std::uint64_t doc{};
        std::string id;
    };
    std::map<std::uint64_t, Element> elements;
    std::map<std::pair<std::uint64_t, std::string>, std::uint64_t> element_ids;
    struct Sound {
        std::size_t mod{};
        std::uint64_t view{};
        double volume = 1.0;
    };
    std::map<std::uint64_t, Sound> sounds; // by handle id, in the order made
    struct Binding {
        std::size_t mod{};
        std::string id;    // "<mod>/<id>"
        std::string local; // the mod's
        std::string label;
        std::uint64_t event{};
    };
    std::map<std::uint64_t, Binding> bindings;       // by handle id
    std::map<std::string, std::uint64_t> binding_of; // "<mod>/<id>" → handle id
    // render.Light's (stage 6): on a world object (its frame), on a car (x
    // to its right, y up, z its front) or at a point; `offset` in that frame.
    struct Light {
        std::size_t mod{};
        std::uint64_t object{}, car{};
        Point point;
        Point offset;
        std::uint32_t colour = 0xFFFFFFFFu;
        double intensity = 1.0, range = 10.0;
        bool enabled = true;
        bool timed = false;
        std::chrono::steady_clock::time_point until{};
    };
    std::map<std::uint64_t, Light> lights;           // by handle id
    // Visual:Node's (after stage 6): a node of an object's model (owner 0)
    // or a car's (owner 1), posed by one mod; drawn at this player only.
    struct Node {
        std::size_t mod{};
        int owner{};
        std::uint64_t of{};   // the object's or the car's id
        std::string name;     // as asked
        Point offset;
        Point rotation;       // degrees, as Visual.Rotation
        Point scale{1, 1, 1};
        bool visible = true;
        double animation = -1.0;
    };
    std::map<std::uint64_t, Node> nodes; // by handle id
    std::map<std::tuple<std::size_t, int, std::uint64_t, std::string>, std::uint64_t> node_of; // (mod, owner, id, folded name)
    // render.MaterialParam's (after stage 6): an object's (owner 0) or a
    // car's (owner 1) colours by one mod; drawn at this player only.
    struct Material {
        Point tint{1, 1, 1};
        Point emission;
    };
    std::map<std::tuple<std::size_t, int, std::uint64_t>, Material> materials; // (mod, owner, id)
    // render.PostEffect's (after stage 6): "Grade" or "Vignette".
    struct Post {
        std::size_t mod{};
        bool vignette = false;
        // "Shader" (§1.17): its file, its text checked, why it does not draw.
        bool shader = false;
        std::string path, error;
        std::shared_ptr<const std::string> body;
        std::uint64_t hash{};
        std::array<std::array<float, 4>, 4> params{};
        bool enabled = true;
        double saturation = 1.0, contrast = 1.0, brightness = 1.0;
        Point tint{1, 1, 1};
        double strength = 0.5, radius = 0.8;
        Point colour;
    };
    std::map<std::uint64_t, Post> posts; // by handle id
    std::map<std::size_t, std::set<std::string>> shader_files; // a mod's shaders read this session
    std::map<std::size_t, std::size_t> drawn;        // a mod's debug shapes this frame
    std::map<std::size_t, std::size_t> undrawn;      // and those over the limit, told once a second
};

namespace {

ViewState& vs_of(ModHost::Impl& impl) {
    return *impl.view_state;
}

[[noreturn]] void raise(lua_State* l, const std::string& message) {
    luaL_error(l, "%s", message.c_str());
}

Mod& running(lua_State* l, const char* what) {
    auto* mod = impl_of(l).mod_of(l);
    if (!mod) raise(l, trf("%s: called outside a mod", what));
    return *mod;
}

// The players' side's view, or the error that says why there is none.
View& view_of(lua_State* l, const char* what) {
    auto& impl = impl_of(l);
    if (impl.side != Side::client) raise(l, trf("%s is the players' (client/): the server opens forms with ui.ShowTo", what));
    if (!impl.view) raise(l, trf("%s: this openRTS shows no mods' documents, sounds or keys here", what));
    return *impl.view;
}

void push_string(lua_State* l, const char* key, const std::string& value) {
    lua_pushlstring(l, value.data(), value.size());
    lua_setfield(l, -2, key);
}

// "a/b/../c" without leaving the mod's root; nullopt above it.
std::optional<std::string> normalised(const std::string_view path) {
    std::vector<std::string> parts;
    std::size_t at = 0;
    while (at <= path.size()) {
        const auto slash = path.find_first_of("/\\", at);
        const auto part = path.substr(at, slash == std::string_view::npos ? std::string_view::npos : slash - at);
        if (part == "..") {
            if (parts.empty()) return std::nullopt;
            parts.pop_back();
        } else if (!part.empty() && part != ".") {
            parts.emplace_back(part);
        }
        if (slash == std::string_view::npos) break;
        at = slash + 1;
    }
    std::string out;
    for (const auto& p : parts) out += (out.empty() ? "" : "/") + p;
    return out;
}

// A file of the mod a document or a sound names: "/x" from its root, else
// from its side's folder, then shared/.
std::optional<std::string> mod_file(const Mod& mod, const std::string_view path, const char* side) {
    std::vector<std::string> candidates;
    if (!path.empty() && (path.front() == '/' || path.front() == '\\')) {
        if (auto p = normalised(path.substr(1))) candidates.push_back(*p);
    } else {
        for (const char* folder : {side, "shared"}) {
            if (auto p = normalised(std::string(folder) + "/" + std::string(path))) candidates.push_back(*p);
        }
    }
    for (const auto& c : candidates) {
        const auto at = core::VirtualPath::parse(c);
        if (at && mod.source.files && mod.source.files->exists(*at) && !mod.source.files->is_directory(*at)) return c;
    }
    return std::nullopt;
}

std::string read_document(lua_State* l, const Mod& mod, const std::string& path, const char* side, const char* what, std::string& resolved) {
    const auto file = mod_file(mod, path, side);
    if (!file) raise(l, trf("%s: no file %s in mod %s (its %s/ or shared/)", what, path.c_str(), mod.id().c_str(), side));
    auto text = mod.source.files->read(*core::VirtualPath::parse(*file));
    if (!text) raise(l, trf("%s: %s not read", what, file->c_str()));
    if (text->size() > document_most) raise(l, trf("%s: %s is over %zu KB", what, file->c_str(), document_most >> 10));
    resolved = *file;
    return std::move(*text);
}

// A size: a vector or a Vector (X, Y) in pixels.
bool size_of(lua_State* l, const int index, std::uint32_t& w, std::uint32_t& h) {
    double v[3]{};
    if (lua_isvector(l, index)) {
        const float* f = lua_tovector(l, index);
        v[0] = f[0];
        v[1] = f[1];
    } else if (!to_vector(l, index, v)) {
        return false;
    }
    if (!(v[0] >= 16.0 && v[0] <= 8192.0 && v[1] >= 16.0 && v[1] <= 8192.0)) raise(l, tr("a size from 16 to 8192 pixels each way expected"));
    w = static_cast<std::uint32_t>(v[0]);
    h = static_cast<std::uint32_t>(v[1]);
    return true;
}

std::optional<std::string> option_string(lua_State* l, const int table, const char* key) {
    if (!lua_istable(l, table)) return std::nullopt;
    lua_getfield(l, table, key);
    std::optional<std::string> out;
    if (lua_isstring(l, -1)) out = lua_tostring(l, -1);
    else if (!lua_isnil(l, -1)) raise(l, trf("options.%s: a string expected", key));
    lua_pop(l, 1);
    return out;
}

std::optional<bool> option_bool(lua_State* l, const int table, const char* key) {
    if (!lua_istable(l, table)) return std::nullopt;
    lua_getfield(l, table, key);
    std::optional<bool> out;
    if (lua_isboolean(l, -1)) out = lua_toboolean(l, -1) != 0;
    else if (!lua_isnil(l, -1)) raise(l, trf("options.%s: true or false expected", key));
    lua_pop(l, 1);
    return out;
}

std::optional<double> option_number(lua_State* l, const int table, const char* key) {
    if (!lua_istable(l, table)) return std::nullopt;
    lua_getfield(l, table, key);
    std::optional<double> out;
    if (lua_isnumber(l, -1)) out = lua_tonumber(l, -1);
    else if (!lua_isnil(l, -1)) raise(l, trf("options.%s: a number expected", key));
    lua_pop(l, 1);
    return out;
}

void option_size(lua_State* l, const int table, std::uint32_t& w, std::uint32_t& h) {
    if (!lua_istable(l, table)) return;
    lua_getfield(l, table, "Size");
    if (!lua_isnil(l, -1) && !size_of(l, lua_gettop(l), w, h)) raise(l, tr("options.Size: a vector (width, height) expected"));
    lua_pop(l, 1);
}

// --- the model ---------------------------------------------------------------

core::json5::Value member_value(lua_State* l, const int index, const std::string& key) {
    const auto text = encode_json5(l, index, true, false);
    if (text.size() > member_most) raise(l, trf("Model.%s: over %zu KB", key.c_str(), member_most >> 10));
    auto parsed = core::json5::parse(text);
    return parsed.ok() ? std::move(*parsed.value) : core::json5::Value{};
}

void put_member(core::json5::Value& object, const std::string& key, core::json5::Value value) {
    for (auto& [k, v] : object.members) {
        if (k == key) {
            v = std::move(value);
            return;
        }
    }
    object.members.emplace_back(key, std::move(value));
}

int model_newindex(lua_State* l) {
    auto& impl = impl_of(l);
    const auto id = static_cast<std::uint64_t>(lua_tonumber(l, lua_upvalueindex(1)));
    if (lua_type(l, 2) != LUA_TSTRING) raise(l, tr("a model's members are named by strings"));
    const std::string key = lua_tostring(l, 2);
    auto& vs = vs_of(impl);
    const auto it = vs.docs.find(id);
    if (it == vs.docs.end()) raise(l, tr("the document is closed"));
    auto& d = it->second;
    auto value = member_value(l, 3, key);
    lua_getref(l, d.cache);
    lua_pushvalue(l, 2);
    lua_pushvalue(l, 3);
    lua_rawset(l, -3);
    lua_pop(l, 1);
    if (d.kind == DocKind::form) {
        put_member(d.pending, key, std::move(value));
    } else if (impl.view) {
        impl.view->set_model(d.view, key, value);
    }
    return 0;
}

int model_iter(lua_State* l) {
    lua_getglobal(l, "next");
    lua_pushvalue(l, lua_upvalueindex(1));
    lua_pushnil(l);
    return 3;
}

// The document's model: its cache (what the mod set, read back) and the
// proxy whose writes go to the view; `initial` (a table, 0 none) copied in
// and into `model`.
void make_model(lua_State* l, ViewState::Doc& d, const std::uint64_t id, const int initial, core::json5::Value& model) {
    model = core::json5::Value{.kind = core::json5::Kind::object};
    lua_newtable(l);
    const int cache = lua_gettop(l);
    if (initial != 0 && lua_istable(l, initial)) {
        lua_pushnil(l);
        while (lua_next(l, initial) != 0) {
            if (lua_type(l, -2) == LUA_TSTRING) {
                const std::string key = lua_tostring(l, -2);
                put_member(model, key, member_value(l, lua_gettop(l), key));
                lua_pushvalue(l, -2);
                lua_pushvalue(l, -2);
                lua_rawset(l, cache);
            }
            lua_pop(l, 1);
        }
    }
    d.cache = lua_ref(l, cache);
    lua_newtable(l); // the proxy
    lua_createtable(l, 0, 4);
    lua_pushvalue(l, cache);
    lua_setfield(l, -2, "__index");
    lua_pushnumber(l, static_cast<double>(id));
    lua_pushcclosure(l, model_newindex, "Model.__newindex", 1);
    lua_setfield(l, -2, "__newindex");
    lua_pushvalue(l, cache);
    lua_pushcclosure(l, model_iter, "Model.__iter", 1);
    lua_setfield(l, -2, "__iter");
    lua_pushstring(l, "locked");
    lua_setfield(l, -2, "__metatable");
    lua_setreadonly(l, -1, true);
    lua_setmetatable(l, -2);
    d.proxy = lua_ref(l, -1);
    lua_pop(l, 2);
}

// --- closing -----------------------------------------------------------------

void forget_elements(ModHost::Impl& impl, const std::uint64_t doc) {
    auto& vs = vs_of(impl);
    for (auto it = vs.elements.begin(); it != vs.elements.end();) {
        if (it->second.doc != doc) {
            ++it;
            continue;
        }
        vs.element_ids.erase({doc, it->second.id});
        impl.host->forget(vs.element, it->first);
        it = vs.elements.erase(it);
    }
}

// A document, screen or form let go: the view's or the player's closed
// unless `by_player` (he closed it himself), its handlers, its handle.
void close_doc(ModHost::Impl& impl, const std::uint64_t id, const bool by_player) {
    auto& vs = vs_of(impl);
    const auto it = vs.docs.find(id);
    if (it == vs.docs.end()) return;
    auto& d = it->second;
    if (d.kind == DocKind::form) {
        if (!by_player && impl.forms) impl.forms->close(d.view);
        vs.by_form.erase(d.view);
        impl.drop_event(d.on_event);
        impl.drop_event(d.closed);
    } else {
        if (!by_player && impl.view) impl.view->close(d.view);
        vs.by_view.erase(d.view);
    }
    for (const auto& [_, event] : d.handlers) impl.drop_event(event);
    for (int* ref : {&d.cache, &d.proxy}) {
        if (*ref != LUA_NOREF) lua_unref(impl.main, *ref);
    }
    forget_elements(impl, id);
    const int kind = d.kind == DocKind::form     ? vs.form
                     : d.kind == DocKind::screen ? vs.screen
                     : d.kind == DocKind::target ? vs.target
                                                 : vs.document;
    vs.docs.erase(it);
    impl.host->forget(kind, id);
}

std::size_t open_of(const ViewState& vs, const std::size_t mod, const DocKind kind) {
    return static_cast<std::size_t>(
        std::count_if(vs.docs.begin(), vs.docs.end(), [&](const auto& e) { return e.second.mod == mod && e.second.kind == kind; }));
}

ViewState::Doc* doc_of(ModHost::Impl& impl, const std::uint64_t id) {
    auto& vs = vs_of(impl);
    const auto it = vs.docs.find(id);
    return it == vs.docs.end() ? nullptr : &it->second;
}

// A document's event pushed as its handler takes it: { Name, Value, Number, Values }.
void push_ui_event(lua_State* l, const UiEvent& e) {
    lua_createtable(l, 0, 4);
    push_string(l, "Name", e.name);
    push_string(l, "Value", e.value);
    if (e.number) {
        lua_pushnumber(l, *e.number);
        lua_setfield(l, -2, "Number");
    }
    lua_createtable(l, 0, static_cast<int>(e.values.size()));
    for (const auto& [name, value] : e.values) push_string(l, name.c_str(), value);
    lua_setreadonly(l, -1, true);
    lua_setfield(l, -2, "Values");
    lua_setreadonly(l, -1, true);
}

// --- the handles' members -------------------------------------------------------

int doc_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    auto* d = doc_of(impl, id);
    if (!d) return 0;
    if (key == "Model") {
        lua_getref(l, d->proxy);
        return 1;
    }
    if (key == "Path") {
        lua_pushlstring(l, d->path.data(), d->path.size());
        return 1;
    }
    if (d->kind == DocKind::form) {
        if (key == "Player") {
            const int kind = player_kind(impl);
            if (kind >= 0) impl.host->push_handle(l, kind, d->player);
            else lua_pushnil(l);
            return 1;
        }
        if (key == "OnEvent" || key == "Closed") {
            impl.push_event(l, key == "OnEvent" ? d->on_event : d->closed, d->mod);
            return 1;
        }
        return 0;
    }
    if (key == "Visible") {
        lua_pushboolean(l, d->visible);
        return 1;
    }
    if (d->kind == DocKind::target) {
        if (key == "Name") {
            lua_pushlstring(l, d->name.data(), d->name.size());
            return 1;
        }
        if (key == "Size") {
            lua_pushvector(l, static_cast<float>(d->width), static_cast<float>(d->height), 0.0f);
            return 1;
        }
        return 0;
    }
    if (d->kind == DocKind::screen) {
        if (key == "Car") {
            const int kind = car_kind(impl);
            if (kind >= 0) impl.host->push_handle(l, kind, d->car);
            else lua_pushnil(l);
            return 1;
        }
        if (key == "Name") {
            lua_pushlstring(l, d->name.data(), d->name.size());
            return 1;
        }
    }
    return 0;
}

bool doc_set(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    auto* d = doc_of(impl, id);
    if (!d || d->kind == DocKind::form || key != "Visible") return false;
    if (!lua_isboolean(l, 3)) raise(l, tr("Visible: true or false expected"));
    d->visible = lua_toboolean(l, 3) != 0;
    if (impl.view) impl.view->set_visible(d->view, d->visible);
    return true;
}


// --- the canvas (Draw) ------------------------------------------------------------

std::uint32_t colour_at(lua_State* l, int index); // render's

// The list a Draw's function fills (null outside one).
std::vector<formats::CanvasCommand>& drawing_of(lua_State* l) {
    auto& vs = vs_of(impl_of(l));
    if (!vs.drawing) raise(l, tr("surface: only inside Draw(function(surface) ... end)"));
    return *vs.drawing;
}

float canvas_number(lua_State* l, const int index) {
    const double v = luaL_checknumber(l, index);
    if (!std::isfinite(v) || std::fabs(v) > formats::canvas_max_coordinate)
        raise(l, trf("surface: argument %d: a number within %g expected", index, static_cast<double>(formats::canvas_max_coordinate)));
    return static_cast<float>(v);
}

float canvas_number_or(lua_State* l, const int index, const float fallback) {
    return lua_isnoneornil(l, index) ? fallback : canvas_number(l, index);
}

void canvas_emit(lua_State* l, const formats::CanvasOp op, std::vector<float> values, std::string text = {}) {
    auto& out = drawing_of(l);
    auto& vs = vs_of(impl_of(l));
    if (out.size() >= formats::canvas_max_commands) {
        ++vs.drawing_dropped;
        return;
    }
    if (text.size() > formats::canvas_max_text) text.resize(formats::canvas_max_text);
    formats::CanvasCommand command{.op = op, .values = std::move(values), .text = std::move(text)};
    if (!formats::canvas_command_valid(command)) raise(l, tr("surface: the drawing's numbers are not ones it takes"));
    out.push_back(std::move(command));
}

// A colour as surface.SetDrawColor takes it: r, g, b [, a] 0..255, or a
// colour as render's ("#rrggbb", a vector 0..1).
void canvas_colour(lua_State* l, const formats::CanvasOp op) {
    float c[4]{255.0f, 255.0f, 255.0f, 255.0f};
    if (lua_type(l, 1) == LUA_TNUMBER) {
        for (int i = 0; i < 4; ++i) {
            if (i == 3 && lua_isnoneornil(l, 4)) break;
            const double v = luaL_checknumber(l, i + 1);
            if (!(v >= 0.0 && v <= 255.0)) raise(l, tr("surface: a colour's parts from 0 to 255 expected"));
            c[i] = static_cast<float>(v);
        }
    } else {
        const auto rgba = colour_at(l, 1);
        for (int i = 0; i < 4; ++i) c[i] = static_cast<float>((rgba >> (24 - 8 * i)) & 0xFFu);
    }
    canvas_emit(l, op, {c[0], c[1], c[2], c[3]});
}

int surface_set_draw_color(lua_State* l) {
    canvas_colour(l, formats::CanvasOp::draw_color);
    return 0;
}

int surface_set_text_color(lua_State* l) {
    canvas_colour(l, formats::CanvasOp::text_color);
    return 0;
}

int surface_draw_rect(lua_State* l) {
    canvas_emit(l, formats::CanvasOp::rect, {canvas_number(l, 1), canvas_number(l, 2), canvas_number(l, 3), canvas_number(l, 4)});
    return 0;
}

int surface_draw_outlined_rect(lua_State* l) {
    canvas_emit(l, formats::CanvasOp::outlined_rect,
                {canvas_number(l, 1), canvas_number(l, 2), canvas_number(l, 3), canvas_number(l, 4), canvas_number_or(l, 5, 1.0f)});
    return 0;
}

int surface_draw_line(lua_State* l) {
    canvas_emit(l, formats::CanvasOp::line,
                {canvas_number(l, 1), canvas_number(l, 2), canvas_number(l, 3), canvas_number(l, 4), canvas_number_or(l, 5, 1.0f)});
    return 0;
}

// {{x =, y =, u =, v =}, ...}: a convex polygon, 3 to 64 points.
int surface_draw_poly(lua_State* l) {
    luaL_checktype(l, 1, LUA_TTABLE);
    const int count = lua_objlen(l, 1);
    if (count < 3 || count > static_cast<int>(formats::canvas_max_points))
        raise(l, trf("surface.DrawPoly: 3 to %zu points expected", formats::canvas_max_points));
    std::vector<float> values;
    values.reserve(static_cast<std::size_t>(count) * 4);
    for (int i = 1; i <= count; ++i) {
        lua_rawgeti(l, 1, i);
        if (!lua_istable(l, -1)) raise(l, tr("surface.DrawPoly: points as { x =, y =, u =, v = } expected"));
        for (const char* key : {"x", "y", "u", "v"}) {
            lua_getfield(l, -1, key);
            const double v = lua_isnumber(l, -1) ? lua_tonumber(l, -1) : 0.0;
            values.push_back(std::isfinite(v) ? static_cast<float>(v) : 0.0f);
            lua_pop(l, 1);
        }
        lua_pop(l, 1);
    }
    canvas_emit(l, formats::CanvasOp::poly, std::move(values));
    return 0;
}

int surface_draw_circle(lua_State* l) {
    canvas_emit(l, formats::CanvasOp::circle, {canvas_number(l, 1), canvas_number(l, 2), canvas_number(l, 3), (std::max)(canvas_number_or(l, 4, 1.0f), 0.001f)});
    return 0;
}

int surface_draw_filled_circle(lua_State* l) {
    canvas_emit(l, formats::CanvasOp::circle, {canvas_number(l, 1), canvas_number(l, 2), canvas_number(l, 3), 0.0f});
    return 0;
}

int surface_set_font(lua_State* l) {
    std::size_t length = 0;
    const char* family = luaL_checklstring(l, 1, &length);
    const float size = std::clamp(canvas_number_or(l, 2, 16.0f), 4.0f, 512.0f);
    const bool bold = lua_toboolean(l, 3) != 0, italic = lua_toboolean(l, 4) != 0;
    canvas_emit(l, formats::CanvasOp::font, {size, bold ? 1.0f : 0.0f, italic ? 1.0f : 0.0f}, std::string(family, length));
    return 0;
}

int surface_set_text_pos(lua_State* l) {
    canvas_emit(l, formats::CanvasOp::text_pos, {canvas_number(l, 1), canvas_number(l, 2)});
    return 0;
}

// (text, align): 0 left, 1 centred, 2 right of the text's place.
int surface_draw_text(lua_State* l) {
    std::size_t length = 0;
    const char* text = luaL_checklstring(l, 1, &length);
    const int align = std::clamp(static_cast<int>(luaL_optinteger(l, 2, 0)), 0, 2);
    canvas_emit(l, formats::CanvasOp::text, {static_cast<float>(align)}, std::string(text, length));
    return 0;
}

// An image of the mod's, its path from its side's folder (client/), as ui.Open's.
int surface_set_material(lua_State* l) {
    std::size_t length = 0;
    const char* path = luaL_checklstring(l, 1, &length);
    const std::string file(path, length);
    if (file.empty() || file.size() > 256 || file.front() == '/' || file.find("..") != std::string::npos
        || file.find_first_of(":\\~") != std::string::npos)
        raise(l, tr("surface.SetMaterial: an image's path in the mod's client/ folder expected (no '/' first, no '..')"));
    canvas_emit(l, formats::CanvasOp::material, {}, file);
    return 0;
}

int surface_no_texture(lua_State* l) {
    canvas_emit(l, formats::CanvasOp::material, {});
    return 0;
}

int surface_draw_textured_rect(lua_State* l) {
    canvas_emit(l, formats::CanvasOp::textured_rect, {canvas_number(l, 1), canvas_number(l, 2), canvas_number(l, 3), canvas_number(l, 4)});
    return 0;
}

int surface_draw_textured_rect_uv(lua_State* l) {
    std::vector<float> n;
    for (int i = 1; i <= 8; ++i) n.push_back(canvas_number(l, i));
    canvas_emit(l, formats::CanvasOp::textured_rect_uv, std::move(n));
    return 0;
}

int surface_draw_textured_rect_rotated(lua_State* l) {
    std::vector<float> n;
    for (int i = 1; i <= 5; ++i) n.push_back(canvas_number(l, i));
    canvas_emit(l, formats::CanvasOp::textured_rect_rotated, std::move(n));
    return 0;
}

int surface_set_scissor(lua_State* l) {
    if (lua_isnoneornil(l, 1)) {
        canvas_emit(l, formats::CanvasOp::scissor, {});
        return 0;
    }
    canvas_emit(l, formats::CanvasOp::scissor, {canvas_number(l, 1), canvas_number(l, 2), canvas_number(l, 3), canvas_number(l, 4)});
    return 0;
}

// (Draw's own) the whole image filled with a colour.
int surface_clear(lua_State* l) {
    canvas_colour(l, formats::CanvasOp::draw_color);
    const auto& vs = vs_of(impl_of(l));
    canvas_emit(l, formats::CanvasOp::rect, {0.0f, 0.0f, static_cast<float>(vs.drawing_width), static_cast<float>(vs.drawing_height)});
    return 0;
}

// The surface table a Draw's function gets: made once, read only.
void push_surface(lua_State* l, ViewState& vs) {
    if (vs.surface != LUA_NOREF) {
        lua_getref(l, vs.surface);
        return;
    }
    static constexpr std::pair<const char*, lua_CFunction> functions[] = {
        {"SetDrawColor", surface_set_draw_color},
        {"SetTextColor", surface_set_text_color},
        {"DrawRect", surface_draw_rect},
        {"DrawOutlinedRect", surface_draw_outlined_rect},
        {"DrawLine", surface_draw_line},
        {"DrawPoly", surface_draw_poly},
        {"DrawCircle", surface_draw_circle},
        {"DrawFilledCircle", surface_draw_filled_circle},
        {"SetFont", surface_set_font},
        {"SetTextPos", surface_set_text_pos},
        {"DrawText", surface_draw_text},
        {"SetMaterial", surface_set_material},
        {"NoTexture", surface_no_texture},
        {"DrawTexturedRect", surface_draw_textured_rect},
        {"DrawTexturedRectUV", surface_draw_textured_rect_uv},
        {"DrawTexturedRectRotated", surface_draw_textured_rect_rotated},
        {"SetScissor", surface_set_scissor},
        {"Clear", surface_clear},
    };
    lua_createtable(l, 0, static_cast<int>(std::size(functions)) + 2);
    for (const auto& [name, function] : functions) {
        lua_pushcfunction(l, function, name);
        lua_setfield(l, -2, name);
    }
    lua_setreadonly(l, -1, true);
    lua_pushvalue(l, -1);
    vs.surface = lua_ref(l, -1);
    lua_pop(l, 1);
}

// doc:Draw(function(surface) ... end): the drawing kept till drawn anew; nil: none.
int doc_draw(lua_State* l, ModHost::Impl& impl, const std::uint64_t id) {
    auto& vs = vs_of(impl);
    std::vector<formats::CanvasCommand> commands;
    if (!lua_isnoneornil(l, 2)) {
        luaL_checktype(l, 2, LUA_TFUNCTION);
        if (vs.drawing) raise(l, tr("Draw: not inside another Draw"));
        const auto* d = doc_of(impl, id);
        vs.drawing = &commands;
        vs.drawing_dropped = 0;
        vs.drawing_width = d && d->width ? d->width : 4096;
        vs.drawing_height = d && d->height ? d->height : 4096;
        lua_pushvalue(l, 2);
        push_surface(l, vs);
        const int status = lua_pcall(l, 1, 0, 0);
        vs.drawing = nullptr;
        if (status != LUA_OK) lua_error(l);
    }
    // Looked up again: the function may have closed it.
    const auto* d = doc_of(impl, id);
    if (!d) return 0;
    if (vs.drawing_dropped > 0 && d->mod < impl.keyed.size() && impl.keyed[d->mod])
        impl.note(*impl.keyed[d->mod], LogLevel::warning, trf("Draw: %zu commands over %zu not drawn", vs.drawing_dropped, formats::canvas_max_commands));
    vs.drawing_dropped = 0;
    if (impl.view) impl.view->set_canvas(d->view, std::move(commands));
    return 0;
}

// target:ShowOn(thing, surface) and Hide(thing?, surface?): a car or a world object.
std::pair<std::uint64_t, std::uint64_t> place_of(lua_State* l, ModHost::Impl& impl, const int index, const char* what) {
    const auto* thing = to_handle(l, index);
    if (thing) {
        if (thing->kind == car_kind(impl)) return {thing->id, 0};
        std::uint64_t car = 0;
        if (const auto object = object_of_handle(impl, *thing, &car)) return {0, *object};
        if (car) return {car, 0};
    }
    raise(l, trf("%s: a car, a world object or its component expected", what));
}

int target_call(lua_State* l, ModHost::Impl& impl, ViewState::Doc& d, const std::uint64_t id, const std::string_view name) {
    if (name == "ShowOn") {
        const auto [car, object] = place_of(l, impl, 2, "Target:ShowOn");
        std::size_t length = 0;
        const char* text = luaL_checklstring(l, 3, &length);
        std::string surface(text, length);
        if (surface.empty() || surface.size() > 128) raise(l, tr("Target:ShowOn: the image's file name of the model (\"screen.ace\") expected"));
        for (auto& c : surface) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const ViewState::Place place{.car = car, .object = object, .surface = surface};
        if (std::find(d.places.begin(), d.places.end(), place) == d.places.end()) {
            if (d.places.size() >= impl.limits.target_places)
                raise(l, trf("Target:ShowOn: over %zu images at once (the limit): Hide one first", impl.limits.target_places));
            d.places.push_back(place);
            if (impl.view) impl.view->place(d.view, car, object, surface, true);
        }
        return 0;
    }
    if (name == "Hide") {
        if (lua_isnoneornil(l, 2)) {
            for (const auto& p : d.places)
                if (impl.view) impl.view->place(d.view, p.car, p.object, p.surface, false);
            d.places.clear();
            return 0;
        }
        const auto [car, object] = place_of(l, impl, 2, "Target:Hide");
        std::string surface = luaL_optstring(l, 3, "");
        for (auto& c : surface) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        std::erase_if(d.places, [&](const ViewState::Place& p) {
            const bool match = p.car == car && p.object == object && (surface.empty() || p.surface == surface);
            if (match && impl.view) impl.view->place(d.view, p.car, p.object, p.surface, false);
            return match;
        });
        return 0;
    }
    if (name == "Destroy") {
        close_doc(impl, id, false);
        return 0;
    }
    return -1;
}

int doc_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    auto* d = doc_of(impl, id);
    if (!d) return -1;
    auto& vs = vs_of(impl);
    if (d->kind == DocKind::form) {
        if (name == "Close") {
            close_doc(impl, id, false);
            return 0;
        }
        return -1;
    }
    if (name == "On") {
        const std::string event = luaL_checkstring(l, 2);
        luaL_checktype(l, 3, LUA_TFUNCTION);
        auto& handler = d->handlers[event];
        if (handler == 0) handler = impl.new_event("Document.On " + event, EventSide::client);
        lua_remove(l, 2);
        impl.push_event(l, handler, d->mod);
        lua_replace(l, 1);
        return connect_event(l, false);
    }
    if (name == "Close") {
        close_doc(impl, id, false);
        return 0;
    }
    if (name == "Draw") return doc_draw(l, impl, id);
    if (d->kind == DocKind::target) return target_call(l, impl, *d, id, name);
    if (d->kind == DocKind::screen) return -1;
    if (name == "Show" || name == "Hide") {
        d->visible = name == "Show";
        if (impl.view) impl.view->set_visible(d->view, d->visible);
        return 0;
    }
    if (name == "GetElementById") {
        const std::string element = luaL_checkstring(l, 2);
        if (!impl.view || !impl.view->element(d->view, element)) {
            lua_pushnil(l);
            return 1;
        }
        auto& handle = vs.element_ids[{id, element}];
        if (handle == 0) {
            handle = impl.new_id();
            vs.elements[handle] = {.doc = id, .id = element};
        }
        impl.host->push_handle(l, vs.element, handle);
        return 1;
    }
    return -1;
}

ViewState::Element* element_of(ModHost::Impl& impl, const std::uint64_t id) {
    auto& vs = vs_of(impl);
    const auto it = vs.elements.find(id);
    return it == vs.elements.end() ? nullptr : &it->second;
}

int element_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    auto* e = element_of(impl, id);
    if (!e) return 0;
    if (key == "ElementId") {
        lua_pushlstring(l, e->id.data(), e->id.size());
        return 1;
    }
    if (key == "InnerRml") {
        const auto* d = doc_of(impl, e->doc);
        const auto rml = d && impl.view ? impl.view->element(d->view, e->id) : std::nullopt;
        if (rml) lua_pushlstring(l, rml->data(), rml->size());
        else lua_pushnil(l);
        return 1;
    }
    return 0;
}

bool element_set(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    auto* e = element_of(impl, id);
    if (!e || key != "InnerRml") return false;
    std::size_t length = 0;
    const char* text = luaL_checklstring(l, 3, &length);
    if (length > document_most) raise(l, trf("Element.InnerRml: over %zu KB", document_most >> 10));
    const auto* d = doc_of(impl, e->doc);
    if (d && impl.view) impl.view->set_element(d->view, e->id, "InnerRml", {}, std::string(text, length));
    return true;
}

int element_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    auto* e = element_of(impl, id);
    if (!e) return -1;
    const auto* d = doc_of(impl, e->doc);
    if (!d || !impl.view) return -1;
    if (name == "SetClass") {
        const std::string cls = luaL_checkstring(l, 2);
        const bool on = lua_toboolean(l, 3) != 0;
        impl.view->set_element(d->view, e->id, "Class", cls, on ? "1" : "");
        return 0;
    }
    if (name == "SetAttribute") {
        const std::string attribute = luaL_checkstring(l, 2);
        const std::string value = luaL_checkstring(l, 3);
        // No code in documents (§6.10): no event attributes from a script either.
        if (attribute.starts_with("on")) raise(l, tr("Element:SetAttribute: no event attributes (on...): a document has no code"));
        impl.view->set_element(d->view, e->id, "Attribute", attribute, value);
        return 0;
    }
    if (name == "Focus") {
        impl.view->set_element(d->view, e->id, "Focus", {}, {});
        return 0;
    }
    return -1;
}

// --- sounds and keys -------------------------------------------------------------

int sound_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    auto& vs = vs_of(impl);
    const auto it = vs.sounds.find(id);
    if (it == vs.sounds.end()) return 0;
    if (key == "Playing") {
        lua_pushboolean(l, impl.view && impl.view->playing(it->second.view));
        return 1;
    }
    if (key == "Volume") {
        lua_pushnumber(l, it->second.volume);
        return 1;
    }
    return 0;
}

bool sound_set(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    auto& vs = vs_of(impl);
    const auto it = vs.sounds.find(id);
    if (it == vs.sounds.end() || key != "Volume") return false;
    const double volume = luaL_checknumber(l, 3);
    if (!(volume >= 0.0 && volume <= 4.0)) raise(l, tr("Volume: from 0 to 4 expected"));
    it->second.volume = volume;
    if (impl.view) impl.view->set_volume(it->second.view, volume);
    return true;
}

int sound_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    (void)l;
    auto& vs = vs_of(impl);
    const auto it = vs.sounds.find(id);
    if (it == vs.sounds.end() || name != "Stop") return -1;
    if (impl.view) impl.view->stop(it->second.view);
    return 0;
}

void unbind(ModHost::Impl& impl, const std::uint64_t id) {
    auto& vs = vs_of(impl);
    const auto it = vs.bindings.find(id);
    if (it == vs.bindings.end()) return;
    if (impl.view) impl.view->unbind(it->second.id);
    impl.drop_event(it->second.event);
    vs.binding_of.erase(it->second.id);
    vs.bindings.erase(it);
    impl.host->forget(vs.binding, id);
}

int binding_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    auto& vs = vs_of(impl);
    const auto it = vs.bindings.find(id);
    if (it == vs.bindings.end()) return 0;
    const auto& b = it->second;
    if (key == "Name") {
        lua_pushlstring(l, b.local.data(), b.local.size());
        return 1;
    }
    if (key == "Key") {
        const auto k = impl.view ? impl.view->key_of(b.id) : std::string{};
        lua_pushlstring(l, k.data(), k.size());
        return 1;
    }
    if (key == "Label") {
        lua_pushlstring(l, b.label.data(), b.label.size());
        return 1;
    }
    return 0;
}

int binding_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    (void)l;
    if (name != "Unbind") return -1;
    unbind(impl, id);
    return 0;
}

// --- ui --------------------------------------------------------------------------

std::vector<std::pair<std::string, std::string>> texts_of(const Mod& mod) {
    return {mod.texts.begin(), mod.texts.end()};
}

// A document's handle made: its model from `model_index` (0 none).
std::uint64_t new_doc(lua_State* l, ModHost::Impl& impl, Mod& mod, const DocKind kind, std::string path, const int model_index,
                      core::json5::Value& model) {
    auto& vs = vs_of(impl);
    const auto id = impl.new_id();
    auto& d = vs.docs[id];
    d.kind = kind;
    d.mod = mod.key;
    d.path = std::move(path);
    make_model(l, d, id, model_index, model);
    return id;
}

int ui_open(lua_State* l) {
    auto& impl = impl_of(l);
    auto& view = view_of(l, "ui.Open");
    auto& mod = running(l, "ui.Open");
    auto& vs = vs_of(impl);
    const std::string path = luaL_checkstring(l, 1);
    if (!lua_isnoneornil(l, 2)) luaL_checktype(l, 2, LUA_TTABLE);
    if (open_of(vs, mod.key, DocKind::document) >= impl.limits.documents)
        raise(l, trf("ui.Open: over %zu documents open at once (the limit): close one first", impl.limits.documents));
    DocumentSpec spec;
    spec.mod = mod.id();
    spec.text = read_document(l, mod, path, "client", "ui.Open", spec.path);
    spec.files = mod.source.files;
    spec.servers = impl.servers_mods;
    spec.texts = texts_of(mod);
    if (auto title = option_string(l, 2, "Title")) spec.title = *title;
    if (auto kind = option_string(l, 2, "Kind")) {
        if (*kind != "window" && *kind != "panel" && *kind != "hud") raise(l, tr("ui.Open: options.Kind \"window\", \"panel\" or \"hud\" expected"));
        spec.kind = *kind;
    }
    if (auto visible = option_bool(l, 2, "Visible")) spec.visible = *visible;
    option_size(l, 2, spec.width, spec.height);
    int model_index = 0;
    if (lua_istable(l, 2)) {
        lua_getfield(l, 2, "Model");
        if (!lua_isnil(l, -1)) {
            if (!lua_istable(l, -1)) raise(l, tr("ui.Open: options.Model: a table expected"));
            model_index = lua_gettop(l);
        }
    }
    const auto id = new_doc(l, impl, mod, DocKind::document, spec.path, model_index, spec.model);
    vs.docs[id].visible = spec.visible;
    vs.docs[id].width = spec.width;
    vs.docs[id].height = spec.height;
    std::string error;
    const auto made = view.open(spec, error);
    if (made == 0) {
        close_doc(impl, id, true);
        raise(l, trf("ui.Open(\"%s\"): %s", path.c_str(), error.c_str()));
    }
    vs.docs[id].view = made;
    vs.by_view[made] = id;
    impl.host->push_handle(l, vs.document, id);
    return 1;
}

int ui_screen(lua_State* l) {
    auto& impl = impl_of(l);
    auto& view = view_of(l, "ui.Screen");
    auto& mod = running(l, "ui.Screen");
    auto& vs = vs_of(impl);
    const auto* car = to_handle(l, 1);
    if (!car || car->kind != car_kind(impl)) luaL_typeerror(l, 1, "Car");
    const std::string name = luaL_checkstring(l, 2);
    luaL_checktype(l, 3, LUA_TTABLE);
    if (open_of(vs, mod.key, DocKind::screen) >= impl.limits.screens)
        raise(l, trf("ui.Screen: over %zu screens at once (the limit): close one first", impl.limits.screens));
    ScreenSpec spec;
    spec.car = car->id;
    spec.name = name;
    const auto surface = option_string(l, 3, "Surface");
    if (!surface || surface->empty()) raise(l, tr("ui.Screen: options.Surface (the shape's image it is drawn over) expected"));
    spec.surface = *surface;
    const auto document = option_string(l, 3, "Document");
    if (!document) raise(l, tr("ui.Screen: options.Document (its RML) expected"));
    spec.document.mod = mod.id();
    spec.document.text = read_document(l, mod, *document, "client", "ui.Screen", spec.document.path);
    spec.document.files = mod.source.files;
    spec.document.servers = impl.servers_mods;
    spec.document.texts = texts_of(mod);
    spec.document.kind = "screen";
    spec.document.width = 512;
    spec.document.height = 256;
    option_size(l, 3, spec.document.width, spec.document.height);
    if (auto rate = option_number(l, 3, "Rate")) {
        if (!(*rate >= 0.0 && *rate <= 240.0)) raise(l, tr("ui.Screen: options.Rate: 0 (every frame) to 240 a second expected"));
        spec.rate = *rate;
    }
    int model_index = 0;
    lua_getfield(l, 3, "Model");
    if (!lua_isnil(l, -1)) {
        if (!lua_istable(l, -1)) raise(l, tr("ui.Screen: options.Model: a table expected"));
        model_index = lua_gettop(l);
    }
    const auto id = new_doc(l, impl, mod, DocKind::screen, spec.document.path, model_index, spec.document.model);
    auto& d = vs.docs[id];
    d.car = spec.car;
    d.name = name;
    d.width = spec.document.width;
    d.height = spec.document.height;
    std::string error;
    const auto made = view.open_screen(spec, error);
    if (made == 0) {
        close_doc(impl, id, true);
        raise(l, trf("ui.Screen(\"%s\"): %s", name.c_str(), error.c_str()));
    }
    vs.docs[id].view = made;
    vs.by_view[made] = id;
    impl.host->push_handle(l, vs.screen, id);
    return 1;
}

// render.Target(name, { Size, Rate }): an image of the mod's own, drawn by
// its Draw and shown over models' images (ShowOn).
int render_target(lua_State* l) {
    auto& impl = impl_of(l);
    auto& view = view_of(l, "render.Target");
    auto& mod = running(l, "render.Target");
    auto& vs = vs_of(impl);
    std::size_t length = 0;
    const char* text = luaL_checklstring(l, 1, &length);
    const std::string name(text, length);
    if (name.empty() || name.size() > 64) raise(l, tr("render.Target: a name (at most 64 bytes) expected"));
    if (!lua_isnoneornil(l, 2)) luaL_checktype(l, 2, LUA_TTABLE);
    if (open_of(vs, mod.key, DocKind::target) >= impl.limits.targets)
        raise(l, trf("render.Target: over %zu at once (the limit): Destroy one first", impl.limits.targets));
    ScreenSpec spec;
    spec.target = true;
    spec.name = name;
    spec.document.mod = mod.id();
    spec.document.text = "<rml><head></head><body></body></rml>";
    spec.document.path = "client/" + name + ".target";
    spec.document.files = mod.source.files;
    spec.document.servers = impl.servers_mods;
    spec.document.kind = "screen";
    spec.document.width = 512;
    spec.document.height = 512;
    if (!lua_isnoneornil(l, 2)) option_size(l, 2, spec.document.width, spec.document.height);
    if (spec.document.width == 0 || spec.document.height == 0 || spec.document.width > 2048 || spec.document.height > 2048)
        raise(l, tr("render.Target: options.Size from 1 to 2048 px each way expected"));
    if (auto rate = lua_isnoneornil(l, 2) ? std::nullopt : option_number(l, 2, "Rate")) {
        if (!(*rate >= 0.0 && *rate <= 240.0)) raise(l, tr("render.Target: options.Rate: 0 (every frame) to 240 a second expected"));
        spec.rate = *rate;
    }
    core::json5::Value none;
    const auto id = new_doc(l, impl, mod, DocKind::target, spec.document.path, 0, none);
    auto& d = vs.docs[id];
    d.name = name;
    d.width = spec.document.width;
    d.height = spec.document.height;
    std::string error;
    const auto made = view.open_screen(spec, error);
    if (made == 0) {
        close_doc(impl, id, true);
        raise(l, trf("render.Target(\"%s\"): %s", name.c_str(), error.c_str()));
    }
    vs.docs[id].view = made;
    vs.by_view[made] = id;
    impl.host->push_handle(l, vs.target, id);
    return 1;
}

int ui_message(lua_State* l) {
    auto& view = view_of(l, "ui.Message");
    std::size_t length = 0;
    const char* text = luaL_checklstring(l, 1, &length);
    if (length > 1024) raise(l, tr("ui.Message: at most 1024 bytes"));
    const std::string kind = luaL_optstring(l, 2, "line");
    if (kind != "box" && kind != "hint" && kind != "line") raise(l, tr("ui.Message: kind \"box\", \"hint\" or \"line\" expected"));
    view.message(std::string(text, length), kind);
    return 0;
}

int ui_show_to(lua_State* l) {
    auto& impl = impl_of(l);
    if (impl.side != Side::server) raise(l, tr("ui.ShowTo is the server's: a player's mod opens its own documents with ui.Open"));
    auto& mod = running(l, "ui.ShowTo");
    if (!mod.source.manifest.has(Permission::players)) raise(l, tr("the mod has no permission 'players' (mod.json5)"));
    auto& vs = vs_of(impl);
    const auto* player = to_handle(l, 1);
    if (!player || player->kind != player_kind(impl)) luaL_typeerror(l, 1, "Player");
    const std::string path = luaL_checkstring(l, 2);
    if (!lua_isnoneornil(l, 3)) luaL_checktype(l, 3, LUA_TTABLE);
    if (!lua_isnoneornil(l, 4)) luaL_checktype(l, 4, LUA_TTABLE);
    if (!impl.forms) raise(l, tr("ui.ShowTo: this server opens no forms"));
    if (open_of(vs, mod.key, DocKind::form) >= impl.limits.forms)
        raise(l, trf("ui.ShowTo: over %zu forms open at once (the limit): close one first", impl.limits.forms));
    FormSpec spec;
    spec.player = player->id;
    spec.mod = mod.id();
    spec.document = read_document(l, mod, path, "client", "ui.ShowTo", spec.source);
    if (auto title = option_string(l, 4, "Title")) spec.title = *title;
    if (auto closable = option_bool(l, 4, "Closable")) spec.closable = *closable;
    option_size(l, 4, spec.width, spec.height);
    const auto id = new_doc(l, impl, mod, DocKind::form, spec.source, lua_istable(l, 3) ? 3 : 0, spec.model);
    std::string error;
    const auto number = impl.forms->open(spec, error);
    if (number == 0) {
        close_doc(impl, id, true);
        lua_pushnil(l);
        lua_pushlstring(l, error.data(), error.size());
        return 2;
    }
    auto& d = vs.docs[id];
    d.view = number;
    d.player = spec.player;
    d.on_event = impl.new_event("Form.OnEvent", EventSide::server);
    d.closed = impl.new_event("Form.Closed", EventSide::server);
    vs.by_form[number] = id;
    impl.host->push_handle(l, vs.form, id);
    return 1;
}

// --- sound -----------------------------------------------------------------------

int play(lua_State* l, const char* what, const int path_index, const int options_index, std::optional<Point> at, const std::uint64_t car) {
    auto& impl = impl_of(l);
    auto& view = view_of(l, what);
    auto& mod = running(l, what);
    auto& vs = vs_of(impl);
    const std::string path = luaL_checkstring(l, path_index);
    if (!lua_isnoneornil(l, options_index)) luaL_checktype(l, options_index, LUA_TTABLE);
    SoundSpec spec;
    const auto file = mod_file(mod, path, "client");
    if (!file) raise(l, trf("%s: no file %s in mod %s (its client/ or shared/)", what, path.c_str(), mod.id().c_str()));
    spec.files = mod.source.files;
    spec.path = *file;
    spec.at = at;
    spec.car = car;
    if (auto v = option_number(l, options_index, "Volume")) {
        if (!(*v >= 0.0 && *v <= 4.0)) raise(l, trf("%s: options.Volume from 0 to 4 expected", what));
        spec.volume = *v;
    }
    if (auto loop = option_bool(l, options_index, "Loop")) spec.loop = *loop;
    if (auto range = option_number(l, options_index, "Range")) {
        if (!(*range >= 0.0 && *range <= 10000.0)) raise(l, trf("%s: options.Range from 0 to 10000 m expected", what));
        spec.range = *range;
    }
    // At its limit the mod's oldest playing sound stops (§1.6).
    std::vector<std::uint64_t> playing;
    for (const auto& [id, s] : vs.sounds) {
        if (s.mod == mod.key && view.playing(s.view)) playing.push_back(id);
    }
    if (playing.size() >= impl.limits.sounds) view.stop(vs.sounds[playing.front()].view);
    // Those that ended are forgotten (their handles read Playing false).
    for (auto it = vs.sounds.begin(); it != vs.sounds.end();) {
        if (it->second.mod == mod.key && !view.playing(it->second.view) && std::find(playing.begin(), playing.end(), it->first) == playing.end()) {
            impl.host->forget(vs.sound, it->first);
            it = vs.sounds.erase(it);
        } else {
            ++it;
        }
    }
    std::string error;
    const auto voice = view.play(spec, error);
    if (voice == 0) raise(l, trf("%s(\"%s\"): %s", what, path.c_str(), error.c_str()));
    const auto id = impl.new_id();
    vs.sounds[id] = {.mod = mod.key, .view = voice, .volume = spec.volume};
    impl.host->push_handle(l, vs.sound, id);
    return 1;
}

int sound_play(lua_State* l) {
    return play(l, "sound.Play", 1, 2, std::nullopt, 0);
}

Point point_at(lua_State* l, const int index) {
    if (lua_isvector(l, index)) {
        const float* f = lua_tovector(l, index);
        return {f[0], f[1], f[2]};
    }
    double v[3];
    if (!to_vector(l, index, v)) luaL_typeerror(l, index, "Vector");
    return {v[0], v[1], v[2]};
}

int sound_at_point(lua_State* l) {
    const auto at = point_at(l, 1);
    return play(l, "sound.AtPoint", 2, 3, at, 0);
}

int sound_at(lua_State* l) {
    auto& impl = impl_of(l);
    const auto* target = to_handle(l, 1);
    if (target && target->kind == car_kind(impl)) return play(l, "sound.At", 2, 3, std::nullopt, target->id);
    // A world object (stage 4): at its place as it is when the sound starts.
    if (target) {
        if (const auto at = object_position(impl, *target)) return play(l, "sound.At", 2, 3, at, 0);
        raise(l, tr("sound.At: a car or a world object as the target"));
    }
    luaL_typeerror(l, 1, "Car");
}

// --- input -----------------------------------------------------------------------

bool good_id(const std::string_view id) {
    if (id.empty() || id.size() > 64) return false;
    return std::all_of(id.begin(), id.end(), [](const char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
    });
}

int input_bind(lua_State* l) {
    auto& impl = impl_of(l);
    auto& view = view_of(l, "input.Bind");
    auto& mod = running(l, "input.Bind");
    auto& vs = vs_of(impl);
    const std::string local = luaL_checkstring(l, 1);
    std::size_t key_length = 0, label_length = 0;
    const char* key = luaL_checklstring(l, 2, &key_length);
    const char* label = luaL_checklstring(l, 3, &label_length);
    luaL_checktype(l, 4, LUA_TFUNCTION);
    if (!good_id(local)) raise(l, tr("input.Bind: an id of letters, digits, _ - . (at most 64) expected"));
    if (key_length == 0 || key_length > 32) raise(l, tr("input.Bind: a key such as \"Ctrl+Shift+I\" expected"));
    if (label_length == 0 || label_length > 128) raise(l, tr("input.Bind: a label (at most 128 bytes) expected: the player sees it"));
    const std::string id = mod.id() + "/" + local;
    if (const auto it = vs.binding_of.find(id); it != vs.binding_of.end()) unbind(impl, it->second);
    const auto count = std::count_if(vs.bindings.begin(), vs.bindings.end(), [&](const auto& b) { return b.second.mod == mod.key; });
    if (static_cast<std::size_t>(count) >= impl.limits.keys) raise(l, trf("input.Bind: over %zu keys (the limit)", impl.limits.keys));
    const auto handle = impl.new_id();
    auto& b = vs.bindings[handle];
    b.mod = mod.key;
    b.id = id;
    b.local = local;
    b.label.assign(label, label_length);
    b.event = impl.new_event("input.Bind " + id, EventSide::client);
    vs.binding_of[id] = handle;
    view.bind(id, std::string(key, key_length), b.label);
    // Its handler connected as an event's: the event at 1, the function at 2.
    impl.push_event(l, b.event, mod.key);
    lua_replace(l, 1);
    lua_pushvalue(l, 4);
    lua_replace(l, 2);
    lua_settop(l, 2);
    (void)connect_event(l, false);
    lua_pop(l, 1);
    impl.host->push_handle(l, vs.binding, handle);
    return 1;
}

int input_unbind(lua_State* l) {
    auto& impl = impl_of(l);
    (void)view_of(l, "input.Unbind");
    auto& mod = running(l, "input.Unbind");
    const std::string id = mod.id() + "/" + luaL_checkstring(l, 1);
    auto& vs = vs_of(impl);
    if (const auto it = vs.binding_of.find(id); it != vs.binding_of.end()) unbind(impl, it->second);
    return 0;
}

// The world object drawn nearest the mouse's ray: its place within 1.5 m of
// the ray (or 1.5 % of its distance, farther off), the nearest share of
// that wins (the objects' outlines are the renderer's, not the host's).
int input_object_under_cursor(lua_State* l) {
    auto& impl = impl_of(l);
    auto& view = view_of(l, "input.ObjectUnderCursor");
    const auto ray = view.cursor_ray();
    std::optional<std::uint64_t> best;
    if (ray) {
        const auto& [o, d] = *ray;
        double best_share = 1.0;
        for (const auto& [id, p] : drawn_object_places(impl)) {
            const double px = p.x - o.x, py = p.y - o.y, pz = p.z - o.z;
            const double t = px * d.x + py * d.y + pz * d.z;
            if (t < 0.5 || t > 5000.0) continue;
            const double ex = px - t * d.x, ey = py - t * d.y, ez = pz - t * d.z;
            const double share = std::sqrt(ex * ex + ey * ey + ez * ez) / (std::max)(1.5, 0.015 * t);
            if (share < best_share) {
                best_share = share;
                best = id;
            }
        }
    }
    if (best) push_world_object(l, impl, *best);
    else lua_pushnil(l);
    return 1;
}

int input_car_under_cursor(lua_State* l) {
    auto& impl = impl_of(l);
    auto& view = view_of(l, "input.CarUnderCursor");
    const auto car = view.car_under_cursor();
    const int kind = car_kind(impl);
    if (car && kind >= 0) impl.host->push_handle(l, kind, *car);
    else lua_pushnil(l);
    return 1;
}

// --- render ----------------------------------------------------------------------

// A colour: "#rgb", "#rrggbb", "#rrggbbaa" or a vector (0..1 each); white when none.
std::uint32_t colour_at(lua_State* l, const int index) {
    if (lua_isnoneornil(l, index)) return 0xFFFFFFFFu;
    if (lua_isvector(l, index)) {
        const float* f = lua_tovector(l, index);
        const auto c = [](const float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
        return c(f[0]) << 24 | c(f[1]) << 16 | c(f[2]) << 8 | 0xFFu;
    }
    std::string text = luaL_checkstring(l, index);
    if (!text.empty() && text.front() == '#') text.erase(0, 1);
    if (text.size() == 3) text = {text[0], text[0], text[1], text[1], text[2], text[2]};
    if (text.size() == 6) text += "ff";
    if (text.size() != 8 || !std::all_of(text.begin(), text.end(), [](const char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }))
        raise(l, tr("a colour \"#rrggbb\", \"#rrggbbaa\" or a vector expected"));
    return static_cast<std::uint32_t>(std::stoul(text, nullptr, 16));
}

double seconds_at(lua_State* l, const int index) {
    const double s = luaL_optnumber(l, index, 0.0);
    if (!(s >= 0.0 && s <= 3600.0)) raise(l, tr("seconds from 0 to 3600 expected"));
    return s;
}

// A mod's shape this frame within its limit; over it not drawn, told once a frame's worth.
bool may_draw(ModHost::Impl& impl, Mod& mod) {
    auto& vs = vs_of(impl);
    auto& n = vs.drawn[mod.key];
    if (n < impl.limits.debug_shapes) {
        ++n;
        return true;
    }
    ++vs.undrawn[mod.key];
    return false;
}

int render_line(lua_State* l) {
    auto& impl = impl_of(l);
    auto& view = view_of(l, "render.Line");
    auto& mod = running(l, "render.Line");
    const auto from = point_at(l, 1);
    const auto to = point_at(l, 2);
    const auto colour = colour_at(l, 3);
    const auto seconds = seconds_at(l, 4);
    if (may_draw(impl, mod)) view.line(from, to, colour, seconds);
    return 0;
}

int render_text(lua_State* l) {
    auto& impl = impl_of(l);
    auto& view = view_of(l, "render.Text");
    auto& mod = running(l, "render.Text");
    const auto at = point_at(l, 1);
    std::size_t length = 0;
    const char* text = luaL_checklstring(l, 2, &length);
    if (length > 256) raise(l, tr("render.Text: at most 256 bytes"));
    const auto colour = colour_at(l, 3);
    const auto seconds = seconds_at(l, 4);
    if (may_draw(impl, mod)) view.text(at, std::string(text, length), colour, seconds);
    return 0;
}

// --- render.Light (stage 6) --------------------------------------------------------

void light_options(lua_State* l, const int options, ViewState::Light& light) {
    if (lua_isnoneornil(l, options)) return;
    luaL_checktype(l, options, LUA_TTABLE);
    lua_getfield(l, options, "Offset");
    if (!lua_isnil(l, -1)) light.offset = point_at(l, -1);
    lua_pop(l, 1);
    lua_getfield(l, options, "Colour");
    if (!lua_isnil(l, -1)) light.colour = colour_at(l, lua_gettop(l));
    lua_pop(l, 1);
    if (const auto v = option_number(l, options, "Intensity")) {
        if (!(*v >= 0.0 && *v <= 16.0)) raise(l, tr("render.Light: options.Intensity from 0 to 16 expected"));
        light.intensity = *v;
    }
    if (const auto v = option_number(l, options, "Range")) {
        if (!(*v >= 0.1 && *v <= 200.0)) raise(l, tr("render.Light: options.Range from 0.1 to 200 m expected"));
        light.range = *v;
    }
    if (const auto v = option_bool(l, options, "Enabled")) light.enabled = *v;
    if (const auto v = option_number(l, options, "Seconds")) {
        if (!(*v >= 0.0 && *v <= 3600.0)) raise(l, tr("seconds from 0 to 3600 expected"));
        if (*v > 0.0) {
            light.timed = true;
            light.until = std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(*v));
        }
    }
}

int render_light(lua_State* l) {
    auto& impl = impl_of(l);
    (void)view_of(l, "render.Light");
    auto& mod = running(l, "render.Light");
    auto& vs = vs_of(impl);
    ViewState::Light light;
    light.mod = mod.key;
    if (const auto* target = to_handle(l, 1)) {
        std::uint64_t car = 0;
        if (target->kind == car_kind(impl)) {
            light.car = target->id;
        } else if (const auto object = object_of_handle(impl, *target, &car)) {
            light.object = *object;
        } else if (car) {
            light.car = car;
        } else {
            raise(l, tr("render.Light: a world object, a component, a car or a Vector as its place"));
        }
    } else {
        light.point = point_at(l, 1);
    }
    light_options(l, 2, light);
    std::size_t count = 0;
    for (const auto& [_, x] : vs.lights) count += x.mod == mod.key ? 1 : 0;
    if (count >= impl.limits.lights) raise(l, trf("render.Light: over %zu lights at once (the limit): Destroy one first", impl.limits.lights));
    const auto id = impl.new_id();
    vs.lights[id] = light;
    impl.host->push_handle(l, vs.light, id);
    return 1;
}

int light_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    const auto& vs = vs_of(impl);
    const auto it = vs.lights.find(id);
    if (it == vs.lights.end()) return 0;
    const auto& x = it->second;
    if (key == "Enabled") lua_pushboolean(l, x.enabled);
    else if (key == "Intensity") lua_pushnumber(l, x.intensity);
    else if (key == "Range") lua_pushnumber(l, x.range);
    else if (key == "Offset") push_vector(l, x.offset.x, x.offset.y, x.offset.z);
    else if (key == "Colour")
        lua_pushvector(l, static_cast<float>((x.colour >> 24) & 0xFFu) / 255.0f, static_cast<float>((x.colour >> 16) & 0xFFu) / 255.0f,
                       static_cast<float>((x.colour >> 8) & 0xFFu) / 255.0f);
    else return 0;
    return 1;
}

bool light_set(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    auto& vs = vs_of(impl);
    const auto it = vs.lights.find(id);
    if (it == vs.lights.end()) return false;
    auto& x = it->second;
    if (key == "Enabled") {
        luaL_checktype(l, 3, LUA_TBOOLEAN);
        x.enabled = lua_toboolean(l, 3) != 0;
    } else if (key == "Intensity") {
        const double v = luaL_checknumber(l, 3);
        if (!(v >= 0.0 && v <= 16.0)) raise(l, tr("render.Light: options.Intensity from 0 to 16 expected"));
        x.intensity = v;
    } else if (key == "Range") {
        const double v = luaL_checknumber(l, 3);
        if (!(v >= 0.1 && v <= 200.0)) raise(l, tr("render.Light: options.Range from 0.1 to 200 m expected"));
        x.range = v;
    } else if (key == "Offset") {
        x.offset = point_at(l, 3);
    } else if (key == "Colour") {
        x.colour = colour_at(l, 3);
    } else {
        return false;
    }
    return true;
}

int light_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    (void)l;
    auto& vs = vs_of(impl);
    if (name != "Destroy") return -1;
    if (vs.lights.erase(id) != 0) impl.host->forget(vs.light, id);
    return 0;
}

int render_index(lua_State* l) {
    auto& impl = impl_of(l);
    const std::string key = luaL_checkstring(l, 2);
    if (key == "Camera") {
        auto& view = view_of(l, "render.Camera");
        const auto c = view.camera();
        if (!c) {
            lua_pushnil(l);
            return 1;
        }
        lua_createtable(l, 0, 4);
        push_vector(l, c->position.x, c->position.y, c->position.z);
        lua_setfield(l, -2, "Position");
        lua_pushvector(l, static_cast<float>(c->forward.x), static_cast<float>(c->forward.y), static_cast<float>(c->forward.z));
        lua_setfield(l, -2, "Forward");
        lua_pushvector(l, static_cast<float>(c->up.x), static_cast<float>(c->up.y), static_cast<float>(c->up.z));
        lua_setfield(l, -2, "Up");
        lua_pushnumber(l, c->fov);
        lua_setfield(l, -2, "Fov");
        lua_setreadonly(l, -1, true);
        return 1;
    }
    (void)impl;
    raise(l, trf("render has no member '%s'", key.c_str()));
}

int ui_index(lua_State* l) {
    const std::string key = luaL_checkstring(l, 2);
    raise(l, trf("ui has no member '%s'", key.c_str()));
}

int sound_index(lua_State* l) {
    const std::string key = luaL_checkstring(l, 2);
    raise(l, trf("sound has no member '%s'", key.c_str()));
}

int input_index(lua_State* l) {
    const std::string key = luaL_checkstring(l, 2);
    raise(l, trf("input has no member '%s'", key.c_str()));
}

void finish(lua_State* l, lua_CFunction index, const char* name) {
    lua_createtable(l, 0, 2);
    lua_pushcfunction(l, index, name);
    lua_setfield(l, -2, "__index");
    lua_pushstring(l, "locked");
    lua_setfield(l, -2, "__metatable");
    lua_setreadonly(l, -1, true);
    lua_setmetatable(l, -2);
    lua_setreadonly(l, -1, true);
}

// --- Visual:Node ----------------------------------------------------------------

int node_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    const auto& vs = vs_of(impl);
    const auto it = vs.nodes.find(id);
    if (it == vs.nodes.end()) return 0;
    const auto& n = it->second;
    if (key == "Name") lua_pushlstring(l, n.name.data(), n.name.size());
    else if (key == "Offset") lua_pushvector(l, static_cast<float>(n.offset.x), static_cast<float>(n.offset.y), static_cast<float>(n.offset.z));
    else if (key == "Rotation") lua_pushvector(l, static_cast<float>(n.rotation.x), static_cast<float>(n.rotation.y), static_cast<float>(n.rotation.z));
    else if (key == "Scale") lua_pushvector(l, static_cast<float>(n.scale.x), static_cast<float>(n.scale.y), static_cast<float>(n.scale.z));
    else if (key == "Visible") lua_pushboolean(l, n.visible);
    else if (key == "Animation") {
        if (n.animation < 0.0) lua_pushnil(l);
        else lua_pushnumber(l, n.animation);
    } else return 0;
    return 1;
}

bool node_set(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    auto& vs = vs_of(impl);
    const auto it = vs.nodes.find(id);
    if (it == vs.nodes.end()) return false;
    auto& n = it->second;
    if (key == "Offset") {
        n.offset = point_at(l, 3);
        if (!(std::abs(n.offset.x) <= 1000.0 && std::abs(n.offset.y) <= 1000.0 && std::abs(n.offset.z) <= 1000.0))
            raise(l, tr("Visual:Node: Offset within 1000 m of the node expected"));
    } else if (key == "Rotation") {
        n.rotation = point_at(l, 3);
        if (!(std::isfinite(n.rotation.x) && std::isfinite(n.rotation.y) && std::isfinite(n.rotation.z))) raise(l, tr("Visual:Node: Rotation in degrees expected"));
    } else if (key == "Scale") {
        n.scale = point_at(l, 3);
        const auto fits = [](const double v) { return v >= 0.0 && v <= 100.0; };
        if (!(fits(n.scale.x) && fits(n.scale.y) && fits(n.scale.z))) raise(l, tr("Visual:Node: Scale from 0 to 100 each expected"));
    } else if (key == "Visible") {
        luaL_checktype(l, 3, LUA_TBOOLEAN);
        n.visible = lua_toboolean(l, 3) != 0;
    } else if (key == "Animation") {
        if (lua_isnil(l, 3)) {
            n.animation = -1.0;
        } else {
            const double v = luaL_checknumber(l, 3);
            if (!(v >= 0.0 && v <= 1.0)) raise(l, tr("Visual:Node: Animation from 0 to 1 (or nil: its rest) expected"));
            n.animation = v;
        }
    } else {
        return false;
    }
    return true;
}

int node_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    (void)l;
    auto& vs = vs_of(impl);
    if (name != "Reset") return -1;
    // Back to the shape's own pose: forgotten, as if never asked.
    if (const auto it = vs.nodes.find(id); it != vs.nodes.end()) {
        vs.node_of.erase({it->second.mod, it->second.owner, it->second.of, core::fold_case(it->second.name)});
        vs.nodes.erase(it);
        impl.host->forget(vs.node, id);
    }
    return 0;
}

// --- render.MaterialParam, render.PostEffect -------------------------------------

// A colour's value: a number (grey), a vector (0..`most` each) or "#rrggbb"
// (0..1); nil: `none`.
Point colour_value(lua_State* l, const int index, const double most, const Point none, const char* what) {
    if (lua_isnoneornil(l, index)) return none;
    Point p;
    if (lua_type(l, index) == LUA_TNUMBER) {
        p.x = p.y = p.z = lua_tonumber(l, index);
    } else if (lua_isvector(l, index)) {
        const float* f = lua_tovector(l, index);
        p = Point{f[0], f[1], f[2]};
    } else {
        const auto c = colour_at(l, index);
        p = Point{static_cast<double>((c >> 24) & 0xFFu) / 255.0, static_cast<double>((c >> 16) & 0xFFu) / 255.0,
                  static_cast<double>((c >> 8) & 0xFFu) / 255.0};
    }
    const auto fits = [most](const double v) { return v >= 0.0 && v <= most; };
    if (!(fits(p.x) && fits(p.y) && fits(p.z))) raise(l, trf("%s from 0 to %g each expected", what, most));
    return p;
}

int render_material_param(lua_State* l) {
    auto& impl = impl_of(l);
    (void)view_of(l, "render.MaterialParam");
    auto& mod = running(l, "render.MaterialParam");
    auto& vs = vs_of(impl);
    int owner = 0;
    std::uint64_t of = 0;
    if (const auto* target = to_handle(l, 1)) {
        std::uint64_t car = 0;
        if (target->kind == car_kind(impl)) {
            owner = 1;
            of = target->id;
        } else if (const auto object = object_of_handle(impl, *target, &car)) {
            of = *object;
        } else if (car) {
            owner = 1;
            of = car;
        }
    }
    if (of == 0) raise(l, tr("render.MaterialParam: a world object, a component or a car as its target"));
    const std::string name = luaL_checkstring(l, 2);
    const auto key = std::tuple{mod.key, owner, of};
    auto found = vs.materials.find(key);
    if (found == vs.materials.end()) {
        std::size_t count = 0;
        for (const auto& [k, _] : vs.materials) count += std::get<0>(k) == mod.key ? 1 : 0;
        if (count >= impl.limits.materials)
            raise(l, trf("render.MaterialParam: over %zu objects and cars at once (the limit): set one back first", impl.limits.materials));
        found = vs.materials.emplace(key, ViewState::Material{}).first;
    }
    auto& m = found->second;
    if (name == "Colour") {
        m.tint = colour_value(l, 3, 16.0, Point{1, 1, 1}, "render.MaterialParam: Colour");
    } else if (name == "Emission") {
        m.emission = colour_value(l, 3, 64.0, Point{}, "render.MaterialParam: Emission");
    } else {
        if (m.tint.x == 1.0 && m.tint.y == 1.0 && m.tint.z == 1.0 && m.emission.x == 0.0 && m.emission.y == 0.0 && m.emission.z == 0.0)
            vs.materials.erase(found);
        raise(l, trf("render.MaterialParam: no parameter '%s' (Colour, Emission)", name.c_str()));
    }
    // Both as authored: nothing kept.
    if (m.tint.x == 1.0 && m.tint.y == 1.0 && m.tint.z == 1.0 && m.emission.x == 0.0 && m.emission.y == 0.0 && m.emission.z == 0.0)
        vs.materials.erase(found);
    return 0;
}

// A shader's Params: up to 4 numbers or vectors, in.params[0..3] (a number its x).
void post_params(lua_State* l, ViewState::Post& p, const int index) {
    luaL_checktype(l, index, LUA_TTABLE);
    const int count = lua_objlen(l, index);
    if (count > 4) raise(l, tr("render.PostEffect: Params: at most 4 numbers or vectors"));
    std::array<std::array<float, 4>, 4> params{};
    for (int i = 0; i < count; ++i) {
        lua_rawgeti(l, index, i + 1);
        float v[3]{};
        if (lua_isvector(l, -1)) {
            const float* f = lua_tovector(l, -1);
            v[0] = f[0];
            v[1] = f[1];
            v[2] = f[2];
        } else if (lua_type(l, -1) == LUA_TNUMBER) {
            v[0] = static_cast<float>(lua_tonumber(l, -1));
        } else {
            raise(l, tr("render.PostEffect: Params: at most 4 numbers or vectors"));
        }
        for (const float x : v)
            if (!std::isfinite(x) || std::fabs(x) > 1.0e6f) raise(l, tr("render.PostEffect: Params: numbers within a million expected"));
        params[i] = {v[0], v[1], v[2], 0.0f};
        lua_pop(l, 1);
    }
    p.params = params;
}

void post_field(lua_State* l, ViewState::Post& p, const std::string_view key, const int index) {
    const auto number = [&](const double low, const double high) {
        const double v = luaL_checknumber(l, index);
        if (!(v >= low && v <= high)) raise(l, trf("render.PostEffect: %s from %g to %g expected", std::string(key).c_str(), low, high));
        return v;
    };
    if (key == "Enabled") {
        luaL_checktype(l, index, LUA_TBOOLEAN);
        p.enabled = lua_toboolean(l, index) != 0;
    } else if (p.shader) {
        if (key != "Params") raise(l, trf("render.PostEffect: %s has no '%s'", "Shader", std::string(key).c_str()));
        post_params(l, p, index);
    } else if (!p.vignette && key == "Saturation") {
        p.saturation = number(0.0, 2.0);
    } else if (!p.vignette && key == "Contrast") {
        p.contrast = number(0.5, 2.0);
    } else if (!p.vignette && key == "Brightness") {
        p.brightness = number(0.0, 4.0);
    } else if (!p.vignette && key == "Tint") {
        p.tint = colour_value(l, index, 2.0, Point{1, 1, 1}, "render.PostEffect: Tint");
    } else if (p.vignette && key == "Strength") {
        p.strength = number(0.0, 1.0);
    } else if (p.vignette && key == "Radius") {
        p.radius = number(0.2, 1.5);
    } else if (p.vignette && key == "Colour") {
        p.colour = colour_value(l, index, 1.0, Point{}, "render.PostEffect: Colour");
    } else {
        raise(l, trf("render.PostEffect: %s has no '%s'", p.vignette ? "Vignette" : "Grade", std::string(key).c_str()));
    }
}

// A shader pass (§1.17): its file read and checked as text; a body that
// fails makes a handle that draws nothing, its Error and the journal say why.
int render_post_shader(lua_State* l, ModHost::Impl& impl, Mod& mod, ViewState& vs) {
    if (!lua_istable(l, 2)) raise(l, tr("render.PostEffect(\"Shader\"): options with Shader (its .wgsl file) expected"));
    const auto path = option_string(l, 2, "Shader");
    if (!path || path->empty()) raise(l, tr("render.PostEffect(\"Shader\"): options with Shader (its .wgsl file) expected"));
    std::size_t count = 0;
    for (const auto& [_, x] : vs.posts) count += x.mod == mod.key && x.shader ? 1 : 0;
    if (count >= impl.limits.post_shaders)
        raise(l, trf("render.PostEffect: over %zu shader passes at once (the limit): Destroy one first", impl.limits.post_shaders));
    const auto file = mod_file(mod, *path, "client");
    if (!file) raise(l, trf("render.PostEffect: no file %s in mod %s (its client/ or shared/)", path->c_str(), mod.id().c_str()));
    auto& files = vs.shader_files[mod.key];
    if (!files.contains(*file) && files.size() >= shader_most_files)
        raise(l, trf("render.PostEffect: over %zu shaders in one mod", shader_most_files));
    auto text = mod.source.files->read(*core::VirtualPath::parse(*file));
    if (!text) raise(l, trf("render.PostEffect: %s not read", file->c_str()));
    files.insert(*file);
    ViewState::Post p;
    p.mod = mod.key;
    p.shader = true;
    p.path = *file;
    if (const auto check = check_shader(*text, ShaderKind::post); !check.ok) {
        p.error = check.error;
        impl.note(mod, LogLevel::warning, trf("render.PostEffect: the shader %s is not drawn: %s", file->c_str(), check.error.c_str()));
    }
    p.hash = core::hash64(*text);
    p.body = std::make_shared<const std::string>(std::move(*text));
    lua_pushnil(l);
    while (lua_next(l, 2) != 0) {
        if (lua_type(l, -2) != LUA_TSTRING) raise(l, tr("render.PostEffect: its options by name expected"));
        const std::string key = lua_tostring(l, -2);
        if (key != "Shader") post_field(l, p, key, lua_gettop(l));
        lua_pop(l, 1);
    }
    const auto id = impl.new_id();
    vs.posts[id] = std::move(p);
    impl.host->push_handle(l, vs.post, id);
    return 1;
}

int render_post_effect(lua_State* l) {
    auto& impl = impl_of(l);
    (void)view_of(l, "render.PostEffect");
    auto& mod = running(l, "render.PostEffect");
    auto& vs = vs_of(impl);
    if (lua_type(l, 1) == LUA_TSTRING && std::string_view(lua_tostring(l, 1)) == "Shader") return render_post_shader(l, impl, mod, vs);
    if (impl.limits.post_effects == 0) raise(l, tr("render.PostEffect: post effects come only from mods the player installed"));
    const std::string kind = luaL_checkstring(l, 1);
    ViewState::Post p;
    p.mod = mod.key;
    if (kind == "Vignette") p.vignette = true;
    else if (kind != "Grade") raise(l, trf("render.PostEffect: no effect '%s' (Grade, Vignette, Shader)", kind.c_str()));
    if (!lua_isnoneornil(l, 2)) {
        luaL_checktype(l, 2, LUA_TTABLE);
        lua_pushnil(l);
        while (lua_next(l, 2) != 0) {
            if (lua_type(l, -2) != LUA_TSTRING) raise(l, tr("render.PostEffect: its options by name expected"));
            const std::string key = lua_tostring(l, -2);
            post_field(l, p, key, lua_gettop(l));
            lua_pop(l, 1);
        }
    }
    std::size_t count = 0;
    for (const auto& [_, x] : vs.posts) count += x.mod == mod.key ? 1 : 0;
    if (count >= impl.limits.post_effects)
        raise(l, trf("render.PostEffect: over %zu post effects at once (the limit): Destroy one first", impl.limits.post_effects));
    const auto id = impl.new_id();
    vs.posts[id] = p;
    impl.host->push_handle(l, vs.post, id);
    return 1;
}

int post_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    const auto& vs = vs_of(impl);
    const auto it = vs.posts.find(id);
    if (it == vs.posts.end()) return 0;
    const auto& p = it->second;
    const auto vec = [l](const Point& v) { lua_pushvector(l, static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)); };
    if (key == "Kind") lua_pushstring(l, p.shader ? "Shader" : p.vignette ? "Vignette" : "Grade");
    else if (key == "Enabled") lua_pushboolean(l, p.enabled);
    else if (p.shader && key == "Shader") lua_pushlstring(l, p.path.data(), p.path.size());
    else if (p.shader && key == "Error") {
        if (p.error.empty()) lua_pushnil(l);
        else lua_pushlstring(l, p.error.data(), p.error.size());
    } else if (p.shader && key == "Params") {
        lua_createtable(l, 4, 0);
        for (int i = 0; i < 4; ++i) {
            lua_pushvector(l, p.params[i][0], p.params[i][1], p.params[i][2]);
            lua_rawseti(l, -2, i + 1);
        }
    }
    else if (!p.vignette && key == "Saturation") lua_pushnumber(l, p.saturation);
    else if (!p.vignette && key == "Contrast") lua_pushnumber(l, p.contrast);
    else if (!p.vignette && key == "Brightness") lua_pushnumber(l, p.brightness);
    else if (!p.vignette && key == "Tint") vec(p.tint);
    else if (p.vignette && key == "Strength") lua_pushnumber(l, p.strength);
    else if (p.vignette && key == "Radius") lua_pushnumber(l, p.radius);
    else if (p.vignette && key == "Colour") vec(p.colour);
    else return 0;
    return 1;
}

bool post_set(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    auto& vs = vs_of(impl);
    const auto it = vs.posts.find(id);
    if (it == vs.posts.end()) return false;
    post_field(l, it->second, key, 3);
    return true;
}

int post_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    (void)l;
    auto& vs = vs_of(impl);
    if (name != "Destroy") return -1;
    if (vs.posts.erase(id) != 0) impl.host->forget(vs.post, id);
    return 0;
}

int car_visual_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    return visual_call(l, impl, 1, id, name);
}

HandleKind kind_named(ModHost::Impl& impl, std::string name, std::function<bool(std::uint64_t)> exists,
                      int (*get)(lua_State*, ModHost::Impl&, std::uint64_t, std::string_view),
                      int (*call)(lua_State*, ModHost::Impl&, std::uint64_t, std::string_view),
                      bool (*set)(lua_State*, ModHost::Impl&, std::uint64_t, std::string_view)) {
    HandleKind k;
    k.name = std::move(name);
    k.server_state = false;
    k.find = [exists = std::move(exists)](const std::uint64_t id) -> void* {
        static int there = 0;
        return exists(id) ? &there : nullptr;
    };
    auto* i = &impl;
    if (get) k.get = [i, get](lua_State* l, const std::uint64_t id, const std::string_view key) { return get(l, *i, id, key); };
    if (call) k.call = [i, call](lua_State* l, const std::uint64_t id, const std::string_view key) { return call(l, *i, id, key); };
    if (set) k.set = [i, set](lua_State* l, const std::uint64_t id, const std::string_view key) { return set(l, *i, id, key); };
    return k;
}

} // namespace

std::optional<std::string> file_of_side(const Mod& mod, const std::string_view path, const char* side) {
    return mod_file(mod, path, side);
}

void open_view(ModHost::Impl& impl) {
    impl.view_state = std::make_shared<ViewState>();
    auto& vs = *impl.view_state;
    auto* i = &impl;
    const auto doc_exists = [i](const DocKind kind) {
        return [i, kind](const std::uint64_t id) {
            const auto* d = doc_of(*i, id);
            return d && d->kind == kind;
        };
    };
    vs.document = impl.host->add_handle_kind(kind_named(impl, "Document", doc_exists(DocKind::document), doc_get, doc_call, doc_set));
    vs.screen = impl.host->add_handle_kind(kind_named(impl, "Screen", doc_exists(DocKind::screen), doc_get, doc_call, doc_set));
    vs.form = impl.host->add_handle_kind(kind_named(impl, "Form", doc_exists(DocKind::form), doc_get, doc_call, nullptr));
    vs.target = impl.host->add_handle_kind(kind_named(impl, "Target", doc_exists(DocKind::target), doc_get, doc_call, doc_set));
    vs.element = impl.host->add_handle_kind(
        kind_named(impl, "Element", [i](const std::uint64_t id) { return element_of(*i, id) != nullptr; }, element_get, element_call, element_set));
    vs.sound = impl.host->add_handle_kind(
        kind_named(impl, "SoundHandle", [i](const std::uint64_t id) { return vs_of(*i).sounds.contains(id); }, sound_get, sound_call, sound_set));
    vs.binding = impl.host->add_handle_kind(
        kind_named(impl, "Binding", [i](const std::uint64_t id) { return vs_of(*i).bindings.contains(id); }, binding_get, binding_call, nullptr));
    vs.light = impl.host->add_handle_kind(
        kind_named(impl, "LightHandle", [i](const std::uint64_t id) { return vs_of(*i).lights.contains(id); }, light_get, light_call, light_set));
    vs.node = impl.host->add_handle_kind(
        kind_named(impl, "VisualNode", [i](const std::uint64_t id) { return vs_of(*i).nodes.contains(id); }, node_get, node_call, node_set));
    vs.post = impl.host->add_handle_kind(
        kind_named(impl, "PostEffect", [i](const std::uint64_t id) { return vs_of(*i).posts.contains(id); }, post_get, post_call, post_set));
    // A car's Visual: its nodes (Node) only; the car is drawn by the game.
    vs.car_visual = impl.host->add_handle_kind(kind_named(
        impl, "CarVisual", [i](const std::uint64_t id) { return i->side == Side::client && slot_car(*i, id, nullptr) != nullptr; }, nullptr,
        car_visual_call, nullptr));
}

int visual_call(lua_State* l, ModHost::Impl& impl, const int owner, const std::uint64_t id, const std::string_view name) {
    if (name != "Node") return -1;
    auto& mod = running(l, "Visual:Node");
    auto& vs = vs_of(impl);
    std::string node = luaL_checkstring(l, 2);
    if (node.empty() || node.size() > 128) raise(l, tr("Visual:Node: a node's name (at most 128 bytes) expected"));
    const auto key = std::tuple{mod.key, owner, id, core::fold_case(node)};
    if (const auto it = vs.node_of.find(key); it != vs.node_of.end()) {
        impl.host->push_handle(l, vs.node, it->second);
        return 1;
    }
    std::size_t count = 0;
    for (const auto& [_, n] : vs.nodes) count += n.mod == mod.key ? 1 : 0;
    if (count >= impl.limits.nodes) raise(l, trf("Visual:Node: over %zu nodes posed at once (the limit): Reset one first", impl.limits.nodes));
    const auto made = impl.new_id();
    vs.nodes[made] = ViewState::Node{.mod = mod.key, .owner = owner, .of = id, .name = std::move(node)};
    vs.node_of[key] = made;
    impl.host->push_handle(l, vs.node, made);
    return 1;
}

void push_car_visual(lua_State* l, ModHost::Impl& impl, const std::uint64_t car) {
    if (impl.side != Side::client) raise(l, tr("Visual is the player's (CLIENT): the server does not draw"));
    impl.host->push_handle(l, vs_of(impl).car_visual, car);
}

namespace {

DrawnNode drawn_node(const ViewState::Node& n) {
    DrawnNode d;
    d.name = n.name;
    d.offset = {static_cast<float>(n.offset.x), static_cast<float>(n.offset.y), static_cast<float>(n.offset.z)};
    const glm::quat q(glm::radians(glm::vec3{static_cast<float>(n.rotation.x), static_cast<float>(n.rotation.y), static_cast<float>(n.rotation.z)}));
    d.rotation = {q.x, q.y, q.z, q.w};
    d.scale = {static_cast<float>(n.scale.x), static_cast<float>(n.scale.y), static_cast<float>(n.scale.z)};
    d.visible = n.visible;
    d.animation = static_cast<float>(n.animation);
    return d;
}

} // namespace

std::map<std::uint64_t, std::pair<std::array<float, 3>, std::array<float, 3>>> object_materials(const ModHost::Impl& impl) {
    std::map<std::uint64_t, std::pair<std::array<float, 3>, std::array<float, 3>>> out;
    if (!impl.view_state) return out;
    for (const auto& [key, m] : impl.view_state->materials) {
        if (std::get<1>(key) != 0) continue;
        // Two mods' on one object: the tints multiplied, the emissions added.
        auto [it, made] = out.try_emplace(std::get<2>(key), std::pair{std::array<float, 3>{1, 1, 1}, std::array<float, 3>{0, 0, 0}});
        it->second.first = {it->second.first[0] * static_cast<float>(m.tint.x), it->second.first[1] * static_cast<float>(m.tint.y),
                            it->second.first[2] * static_cast<float>(m.tint.z)};
        it->second.second = {it->second.second[0] + static_cast<float>(m.emission.x), it->second.second[1] + static_cast<float>(m.emission.y),
                             it->second.second[2] + static_cast<float>(m.emission.z)};
    }
    return out;
}

std::map<std::uint64_t, std::vector<DrawnNode>> object_nodes(const ModHost::Impl& impl) {
    std::map<std::uint64_t, std::vector<DrawnNode>> out;
    if (!impl.view_state) return out;
    for (const auto& [_, n] : impl.view_state->nodes) {
        if (n.owner == 0) out[n.of].push_back(drawn_node(n));
    }
    return out;
}

void push_ui(lua_State* l, ModHost::Impl& impl, Mod& mod) {
    (void)impl;
    (void)mod;
    lua_createtable(l, 0, 4);
    set_function(l, "Open", ui_open);
    set_function(l, "Screen", ui_screen);
    set_function(l, "Message", ui_message);
    set_function(l, "ShowTo", ui_show_to);
    finish(l, ui_index, "ui.__index");
}

void push_sound(lua_State* l, ModHost::Impl& impl, Mod& mod) {
    (void)impl;
    (void)mod;
    lua_createtable(l, 0, 3);
    set_function(l, "Play", sound_play);
    set_function(l, "At", sound_at);
    set_function(l, "AtPoint", sound_at_point);
    finish(l, sound_index, "sound.__index");
}

void push_input(lua_State* l, ModHost::Impl& impl, Mod& mod) {
    (void)impl;
    (void)mod;
    lua_createtable(l, 0, 4);
    set_function(l, "Bind", input_bind);
    set_function(l, "Unbind", input_unbind);
    set_function(l, "ObjectUnderCursor", input_object_under_cursor);
    set_function(l, "CarUnderCursor", input_car_under_cursor);
    finish(l, input_index, "input.__index");
}

void push_render(lua_State* l, ModHost::Impl& impl, Mod& mod) {
    (void)impl;
    (void)mod;
    lua_createtable(l, 0, 3);
    set_function(l, "Line", render_line);
    set_function(l, "Text", render_text);
    set_function(l, "Light", render_light);
    set_function(l, "MaterialParam", render_material_param);
    set_function(l, "PostEffect", render_post_effect);
    set_function(l, "Target", render_target);
    finish(l, render_index, "render.__index");
}

void view_frame(ModHost::Impl& impl) {
    if (!impl.view_state) return;
    auto& vs = vs_of(impl);
    // The debug shapes over a mod's limit last frame, told once a second's worth.
    for (auto& [key, count] : vs.undrawn) {
        if (count == 0 || impl.frames % 60 != 0) continue;
        if (key < impl.keyed.size() && impl.keyed[key])
            impl.note(*impl.keyed[key], LogLevel::warning, trf("render: %zu debug lines and labels over %zu a frame not drawn", count, impl.limits.debug_shapes));
        count = 0;
    }
    vs.drawn.clear();
    // Colours whose object or car went.
    for (auto it = vs.materials.begin(); it != vs.materials.end();) {
        const auto [mod, owner, of] = it->first;
        (void)mod;
        const bool gone = owner == 0 ? !object_pose(impl, of) : slot_car(impl, of, nullptr) == nullptr;
        it = gone ? vs.materials.erase(it) : std::next(it);
    }
    // Posed nodes whose object or car went.
    for (auto it = vs.nodes.begin(); it != vs.nodes.end();) {
        const auto& n = it->second;
        const bool gone = n.owner == 0 ? !object_pose(impl, n.of) : slot_car(impl, n.of, nullptr) == nullptr;
        if (!gone) {
            ++it;
            continue;
        }
        vs.node_of.erase({n.mod, n.owner, n.of, core::fold_case(n.name)});
        impl.host->forget(vs.node, it->first);
        it = vs.nodes.erase(it);
    }
    // Lights whose Seconds ran out, or whose object went.
    const auto now = std::chrono::steady_clock::now();
    for (auto it = vs.lights.begin(); it != vs.lights.end();) {
        if ((it->second.timed && now >= it->second.until) || (it->second.object && !object_pose(impl, it->second.object))) {
            impl.host->forget(vs.light, it->first);
            it = vs.lights.erase(it);
        } else {
            ++it;
        }
    }
    if (!impl.view) return;
    for (const auto made : impl.view->take_closed()) {
        const auto it = vs.by_view.find(made);
        if (it == vs.by_view.end()) continue;
        auto* d = doc_of(impl, it->second);
        if (!d) continue;
        d->visible = false;
        if (const auto h = d->handlers.find("Closed"); h != d->handlers.end()) impl.fire(h->second, [](lua_State*) { return 0; });
    }
    for (const auto& e : impl.view->take_events()) {
        const auto it = vs.by_view.find(e.document);
        if (it == vs.by_view.end()) continue;
        auto* d = doc_of(impl, it->second);
        if (!d) continue;
        const auto h = d->handlers.find(e.name);
        if (h == d->handlers.end()) continue;
        impl.fire(h->second, [&e](lua_State* l) {
            push_ui_event(l, e);
            return 1;
        });
    }
    for (const auto& id : impl.view->take_pressed()) {
        const auto it = vs.binding_of.find(id);
        if (it == vs.binding_of.end()) continue;
        const auto b = vs.bindings.find(it->second);
        if (b != vs.bindings.end()) impl.fire(b->second.event, [](lua_State*) { return 0; });
    }
}

void view_slot(ModHost::Impl& impl) {
    if (!impl.view_state || !impl.forms) return;
    auto& vs = vs_of(impl);
    for (const auto& reply : impl.forms->take()) {
        const auto it = vs.by_form.find(reply.form);
        if (it == vs.by_form.end()) continue;
        const auto id = it->second;
        auto* d = doc_of(impl, id);
        if (!d) continue;
        if (reply.closed) {
            impl.fire(d->closed, [](lua_State*) { return 0; });
            close_doc(impl, id, true);
            continue;
        }
        impl.fire(d->on_event, [&reply](lua_State* l) {
            lua_pushlstring(l, reply.name.data(), reply.name.size());
            lua_createtable(l, 0, static_cast<int>(reply.values.size()));
            for (const auto& [name, value] : reply.values) {
                lua_pushlstring(l, value.data(), value.size());
                lua_setfield(l, -2, name.c_str());
            }
            lua_setreadonly(l, -1, true);
            lua_pushlstring(l, reply.value.data(), reply.value.size());
            return 3;
        });
    }
}

void view_end_tick(ModHost::Impl& impl) {
    if (!impl.view_state || !impl.forms) return;
    for (auto& [_, d] : vs_of(impl).docs) {
        if (d.kind != DocKind::form || d.pending.members.empty()) continue;
        impl.forms->set_model(d.view, d.pending);
        d.pending.members.clear();
    }
}

void view_mod_gone(ModHost::Impl& impl, Mod& mod) {
    if (!impl.view_state) return;
    auto& vs = vs_of(impl);
    std::vector<std::uint64_t> docs;
    for (const auto& [id, d] : vs.docs) {
        if (d.mod == mod.key) docs.push_back(id);
    }
    for (const auto id : docs) close_doc(impl, id, false);
    for (auto it = vs.sounds.begin(); it != vs.sounds.end();) {
        if (it->second.mod != mod.key) {
            ++it;
            continue;
        }
        if (impl.view) impl.view->stop(it->second.view);
        impl.host->forget(vs.sound, it->first);
        it = vs.sounds.erase(it);
    }
    std::vector<std::uint64_t> keys;
    for (const auto& [id, b] : vs.bindings) {
        if (b.mod == mod.key) keys.push_back(id);
    }
    for (const auto id : keys) unbind(impl, id);
    for (auto it = vs.materials.begin(); it != vs.materials.end();) it = std::get<0>(it->first) == mod.key ? vs.materials.erase(it) : std::next(it);
    for (auto it = vs.posts.begin(); it != vs.posts.end();) {
        if (it->second.mod != mod.key) {
            ++it;
            continue;
        }
        impl.host->forget(vs.post, it->first);
        it = vs.posts.erase(it);
    }
    for (auto it = vs.nodes.begin(); it != vs.nodes.end();) {
        if (it->second.mod != mod.key) {
            ++it;
            continue;
        }
        vs.node_of.erase({it->second.mod, it->second.owner, it->second.of, core::fold_case(it->second.name)});
        impl.host->forget(vs.node, it->first);
        it = vs.nodes.erase(it);
    }
    for (auto it = vs.lights.begin(); it != vs.lights.end();) {
        if (it->second.mod == mod.key) {
            impl.host->forget(vs.light, it->first);
            it = vs.lights.erase(it);
        } else {
            ++it;
        }
    }
    vs.drawn.erase(mod.key);
    vs.undrawn.erase(mod.key);
}

std::vector<DrawnCar> ModHost::drawn_cars() const {
    std::vector<DrawnCar> out;
    if (!impl_->view_state) return out;
    std::map<std::uint64_t, std::size_t> at;
    for (const auto& [_, n] : impl_->view_state->nodes) {
        if (n.owner != 1) continue;
        const auto [it, made] = at.try_emplace(n.of, out.size());
        if (made) out.push_back({.car = n.of});
        out[it->second].nodes.push_back(drawn_node(n));
    }
    for (const auto& [key, m] : impl_->view_state->materials) {
        if (std::get<1>(key) != 1) continue;
        const auto [it, made] = at.try_emplace(std::get<2>(key), out.size());
        if (made) out.push_back({.car = std::get<2>(key)});
        auto& c = out[it->second];
        c.tint = {c.tint[0] * static_cast<float>(m.tint.x), c.tint[1] * static_cast<float>(m.tint.y), c.tint[2] * static_cast<float>(m.tint.z)};
        c.emission = {c.emission[0] + static_cast<float>(m.emission.x), c.emission[1] + static_cast<float>(m.emission.y),
                      c.emission[2] + static_cast<float>(m.emission.z)};
    }
    return out;
}

std::vector<DrawnPostShader> ModHost::drawn_post_shaders() const {
    std::vector<DrawnPostShader> out;
    const auto& impl = *impl_;
    if (!impl.view_state) return out;
    for (const auto& [id, p] : impl.view_state->posts) {
        if (!p.shader || !p.enabled || !p.error.empty() || !p.body) continue;
        if (p.mod >= impl.keyed.size() || !impl.keyed[p.mod]) continue;
        out.push_back({.id = id, .mod = impl.keyed[p.mod]->id(), .path = p.path, .body = p.body, .hash = p.hash, .params = p.params});
    }
    return out;
}

void ModHost::shader_failed(const std::uint64_t id, const std::string& why) {
    auto& impl = *impl_;
    if (!impl.view_state) return;
    const auto it = impl.view_state->posts.find(id);
    if (it == impl.view_state->posts.end() || it->second.error == why) return;
    it->second.error = why;
    if (it->second.mod < impl.keyed.size() && impl.keyed[it->second.mod])
        impl.note(*impl.keyed[it->second.mod], LogLevel::warning,
                  trf("render.PostEffect: the shader %s is not drawn: %s", it->second.path.c_str(), why.c_str()));
}

DrawnPost ModHost::drawn_post() const {
    DrawnPost out;
    if (!impl_->view_state) return out;
    for (const auto& [_, p] : impl_->view_state->posts) {
        if (!p.enabled || p.shader) continue;
        if (!p.vignette) {
            out.saturation *= static_cast<float>(p.saturation);
            out.contrast *= static_cast<float>(p.contrast);
            out.brightness *= static_cast<float>(p.brightness);
            out.tint = {out.tint[0] * static_cast<float>(p.tint.x), out.tint[1] * static_cast<float>(p.tint.y), out.tint[2] * static_cast<float>(p.tint.z)};
        } else if (p.strength > out.vignette) {
            out.vignette = static_cast<float>(p.strength);
            out.vignette_radius = static_cast<float>(p.radius);
            out.vignette_colour = {static_cast<float>(p.colour.x), static_cast<float>(p.colour.y), static_cast<float>(p.colour.z)};
        }
    }
    return out;
}

std::vector<DrawnLight> ModHost::drawn_lights() const {
    std::vector<DrawnLight> out;
    auto& impl = *impl_;
    if (!impl.view_state) return out;
    for (const auto& [id, x] : vs_of(impl).lights) {
        if (!x.enabled || x.intensity <= 0.0) continue;
        std::optional<Point> at;
        if (x.object) {
            // The offset turned with the object (the scene's quaternion).
            if (const auto pose = object_pose(impl, x.object)) {
                const auto& q = pose->rotation;
                const double vx = x.offset.x, vy = x.offset.y, vz = x.offset.z;
                const double tx = 2.0 * (q[1] * vz - q[2] * vy), ty = 2.0 * (q[2] * vx - q[0] * vz), tz = 2.0 * (q[0] * vy - q[1] * vx);
                at = Point{pose->position.x + vx + q[3] * tx + (q[1] * tz - q[2] * ty),
                           pose->position.y + vy + q[3] * ty + (q[2] * tx - q[0] * tz),
                           pose->position.z + vz + q[3] * tz + (q[0] * ty - q[1] * tx)};
            }
        } else if (x.car) {
            // x to its right, y up, z its front.
            if (const auto frame = car_frame(impl, x.car)) {
                const auto& [p, f] = *frame;
                at = Point{p.x + f.z * x.offset.x + f.x * x.offset.z, p.y + x.offset.y, p.z - f.x * x.offset.x + f.z * x.offset.z};
            }
        } else {
            at = Point{x.point.x + x.offset.x, x.point.y + x.offset.y, x.point.z + x.offset.z};
        }
        if (!at) continue;
        const auto channel = [&](const int shift) { return static_cast<float>(((x.colour >> shift) & 0xFFu) / 255.0 * x.intensity); };
        out.push_back({.id = id, .position = *at, .colour = {channel(24), channel(16), channel(8)}, .range = static_cast<float>(x.range)});
    }
    return out;
}

} // namespace openrts::mods
