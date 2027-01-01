// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Stage 4 of the mods' API (docs/mods-api.md §6.3, §6.4): the world's
// objects (a scene of the session's; at a player the server's he was sent
// and his own view objects beside them), their components (the engine's
// and the mods' classes, COMPONENT), their handles, the commands that change
// them, and what the server sends each player of them (protocol v2
// revision 3, world_objects: a JSON5 text this file packs and unpacks).
// Stage 5: the cars' components (§6.4, "Where a car's mod components come
// from"), each on a hidden object of its own the world's queries leave out.

#include "host_internal.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include <glm/gtc/quaternion.hpp>

#include <openrts/core/json5.hpp>
#include <openrts/mods/manifest.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::mods {

using ui::tr;
using ui::trf;
namespace json5 = core::json5;

namespace {

constexpr std::size_t objects_most = 10000;    // a mod's world objects (§1.6)
constexpr std::size_t body_most = 256u << 10;  // a world_objects message: the rest in the next one
constexpr double rescan_s = 1.0;               // a player's relevance looked at again
constexpr double player_rate = 512.0 * 1024.0;  // bytes a second of objects to a player; the rest wait (§1.6)
constexpr double near_default = 2000.0;        // m: "Near" without a Radius

[[noreturn]] void raise(lua_State* l, const std::string& message) {
    luaL_error(l, "%s", message.c_str());
}

// What a field of a mod's class is sent as (§6.4, "Replication").
enum class Sent : std::uint8_t { no, always, initial };

// A component class of a mod (COMPONENT): its table in the mod's state, its
// fields described for the reflection once it is first used.
struct ClassData {
    std::string name;       // "<mod id>/<Name>"
    std::string short_name; // "<Name>"
    std::string mod_id;
    std::size_t mod{};      // its version's key
    int table = LUA_NOREF;
    bool finished = false, finishing = false;
    std::string label;
    int version = 1;
    const ClassData* base = nullptr;
    std::string relevance = "Always";
    double radius = 0.0;
    double net_rate = 0.0;
    // Its fields (what is sent of them: Meta::replicated, Meta::initial),
    // its Version and Migrate (reflect: version, migrate).
    reflect::TypeInfo type;
    std::vector<reflect::Value> defaults;
    std::deque<std::string> texts;    // the members' labels and units (Meta's views)
};

// A component of a mod's class: its fields' values in the class's order.
class LuauComponent final : public scene::Component {
public:
    explicit LuauComponent(const ClassData& c) : klass(&c), values(c.defaults) {}
    [[nodiscard]] const reflect::TypeInfo& type() const noexcept override { return klass->type; }
    [[nodiscard]] std::string_view type_name() const noexcept override { return klass->name; }
    [[nodiscard]] void* data() noexcept override { return this; }

    const ClassData* klass;
    std::vector<reflect::Value> values;
};

// How an object looks at this player (never sent, never saved).
struct VisualData {
    glm::vec3 offset{0.0f};
    glm::vec3 rotation{0.0f}; // degrees
    glm::vec3 scale{1.0f};
    bool visible = true;
};

struct ObjectInfo {
    std::string mod;           // the mod that made it (its limit); "" none
    bool view = false;         // a player's own (not the server's)
    bool dying = false;        // destroyed: Destroying and Destroy at the next slot or frame
    std::vector<std::string> tags;
    VisualData visual;
    // The server's: the revision of its last change, of its name, active,
    // parent and tags, of its list of components; NetRate's last publishing.
    std::uint64_t revision{}, meta{}, structure{};
    double published_at = -1e18;
    std::uint64_t pending_parent{}; // a player's: its parent not here yet
    std::uint64_t car{};       // a car's component's (its WagonId): left out of the world's queries
};

struct ComponentInfo {
    std::uint64_t id{};
    scene::Component* component = nullptr;
    scene::ObjectId object{};
    bool enabled = true;
    bool started = false;      // its Start ran (or it has none to run)
    bool dying = false;        // removed: its Destroy at the next slot or frame
    std::uint64_t made{}, revision{}, enabled_revision{};
    std::vector<std::uint64_t> fields; // each member of its type: its last change
    std::uint64_t remote{};    // a player's: the server's id of it
};

// The fields set for a car alone (§6.5, car:SetData): on the car as an
// engine component, so the players get them as any component's fields.
struct CarDataSet final : scene::ComponentOf<CarDataSet> {
    std::string fields = "{}"; // a JSON5 object: the files' paths → values
    std::string by = "{}";     // who set them: paths → mods' ids (nobody named: left out)
    // Its text read, once per text.
    std::string parsed_of;
    core::json5::Value parsed;
};

void describe(reflect::Type<CarDataSet>& type) {
    type.name("CarDataSet");
    type.field("fields", &CarDataSet::fields, {.replicated = true});
    type.field("by", &CarDataSet::by, {.replicated = true});
}

// A command's payload (CommandRecord::payload).
struct Change {
    enum class What : std::uint8_t { create, destroy, add, remove, tag, untag, enable, set, car_add, car_remove } what{};
    scene::ObjectId object{};
    std::uint64_t component{};
    std::string mod;
    std::string name;
    scene::ObjectId parent{};
    std::optional<glm::dvec3> position;
    std::optional<glm::quat> rotation;
    std::vector<std::string> tags;
    std::vector<std::unique_ptr<scene::Component>> made;
    std::string text;
    bool flag = false;
    std::vector<std::pair<const reflect::Member*, reflect::Value>> fields;
    std::uint64_t car{}; // car.add, car.remove: its WagonId
};

struct Queued {
    enum class What : std::uint8_t { field, changed } what{};
    std::uint64_t component{};
    scene::ObjectId object{};
    std::string name;
    reflect::Value old;
};

struct PlayerView {
    std::unordered_map<scene::ObjectId, std::uint64_t> sent; // the revision he has
    double scanned = -1e18;
    double allowance = player_rate; // bytes he may be sent now (a second's worth at most)
};

// A car the mods' components know (stage 5, §6.4): on the server its
// levels and its components' objects; at a player those the server sent.
struct CarInfo {
    std::vector<CarComponentSpec> specs; // levels 1 - 3, asked once
    std::string file;                    // for the journal
    std::map<std::string, scene::ObjectId> objects; // a class's name → the object its component is on
    std::map<std::string, int> levels;   // a class's name → the level that decided it (1 - 4)
    std::map<std::string, bool> instance; // level 4: added (true) or removed by a command
    bool seen = false;
    bool asked = false;                  // its levels were asked of the world
    bool resolved = false;               // and resolved once
    // Its components' Tick (§1.6): operations a tick on average, skipping over
    // the limit (counted, not timed: the same ticks skipped on any computer).
    double average_ops = 0.0, spent_ops = 0.0;
    std::uint64_t ticked = 0;            // the tick it was last looked at in
    bool skipping = false;
    std::uint64_t skipped = 0;
};

// A component's Emit waiting for its mod's slot (components.Emitted).
struct Emitted {
    std::size_t mod{};
    std::uint64_t component{};
    std::string name;
    int values = LUA_NOREF; // a table { n = count, ... } in the mods' state
};

} // namespace

struct ObjectState {
    scene::Scene scene;
    scene::Registry registry;
    std::unordered_map<scene::ObjectId, ObjectInfo> info;
    std::unordered_map<std::uint64_t, ComponentInfo> components;
    std::unordered_map<const scene::Component*, std::uint64_t> ids;
    std::uint64_t next_component = 0;
    int object_kind = -1, component_kind = -1, visual_kind = -1;
    // What Luau sees of an object, of every component's handle (its
    // methods and events; a component's fields are its type's), of the
    // Transform, of a Visual: described here, by hand (they are views, not
    // C++ types of their own).
    reflect::TypeInfo object_type, component_type, transform_type, visual_type;
    // Their events (h.Changed:Connect, reflect::Event): fired by these.
    const reflect::Event* changed = nullptr;       // Object.Changed
    const reflect::Event* destroying = nullptr;    // Object.Destroying
    const reflect::Event* field_changed = nullptr; // Component.FieldChanged
    // Each mod version's classes by their short names (never freed: their
    // descriptions are held by the handles' field index).
    std::map<std::size_t, std::map<std::string, std::unique_ptr<ClassData>>> classes;
    std::map<std::string, std::size_t> counts; // objects per mod id
    std::map<std::string, std::size_t> asked;  // created this tick, not applied yet
    std::uint64_t creates = 0;
    std::vector<std::uint64_t> to_start;
    std::vector<Queued> queued;
    bool ticking_dirty = true;
    std::vector<std::uint64_t> ticking;
    // The server's replication.
    std::uint64_t revision = 0;
    std::unordered_set<scene::ObjectId> dirty;
    std::vector<scene::ObjectId> gone;
    std::map<std::uint64_t, PlayerView> players;
    std::function<void(std::uint64_t, std::string)> out;
    double clock = 0.0;
    // A player's.
    std::deque<std::string> received;
    bool server_gone = false;
    std::unordered_map<std::uint64_t, std::uint64_t> remote; // the server's component id → ours
    // Stage 5: the cars' components; the classes' changes (a car's levels
    // looked at again); the words of Emit; what the journal was told once.
    std::unordered_map<std::uint64_t, CarInfo> cars;
    std::uint64_t classes_epoch = 1, cars_epoch = 0;
    double cars_read_at = -1e18;
    std::uint64_t ticks = 0;
    std::map<std::size_t, std::uint64_t> emitted_events; // a mod's version → its components.Emitted
    std::map<std::size_t, std::size_t> emits;           // a mod's version → its Emit this tick
    std::vector<Emitted> words;
    std::set<std::string> said;
};

namespace {

ObjectState& os_of(ModHost::Impl& impl) {
    return *impl.objects;
}

LuauComponent* luau(scene::Component* c) {
    return dynamic_cast<LuauComponent*>(c);
}

// --- classes -----------------------------------------------------------------------

bool class_name_ok(const std::string& name) {
    if (name.empty() || name.size() > 64 || !std::isalpha(static_cast<unsigned char>(name[0]))) return false;
    for (const char c : name) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') return false;
    }
    return true;
}

// The mods whose classes are looked at: the running versions, and the
// version asking (a reload's new one, made aside).
std::vector<const Mod*> live_mods(const ModHost::Impl& impl, const Mod* asking) {
    std::vector<const Mod*> out;
    for (const auto& m : impl.mods) {
        if (asking && m->id() == asking->id()) continue;
        out.push_back(m.get());
    }
    if (asking) out.push_back(asking);
    return out;
}

ClassData* class_of(ObjectState& os, const Mod& mod, const std::string& short_name) {
    const auto it = os.classes.find(mod.key);
    if (it == os.classes.end()) return nullptr;
    const auto c = it->second.find(short_name);
    return c == it->second.end() ? nullptr : c->second.get();
}

// A type by name for `asking`: the engine's ("Light"), a mod's in full
// ("barrier/Barrier") or short while one mod has it. Null and `error` (empty:
// no such type).
const reflect::TypeInfo* engine_type(ObjectState& os, const std::string& name) {
    const auto* type = os.registry.find(name);
    return type && !scene::editor_only(*type) ? type : nullptr;
}

ClassData* resolve_class(ModHost::Impl& impl, ObjectState& os, const std::string& name, const Mod* asking, std::string& error) {
    if (const auto slash = name.find('/'); slash != std::string::npos) {
        const auto id = name.substr(0, slash);
        const auto short_name = name.substr(slash + 1);
        const Mod* mod = asking && asking->id() == id ? asking : impl.find(id);
        return mod ? class_of(os, *mod, short_name) : nullptr;
    }
    std::vector<ClassData*> found;
    for (const auto* m : live_mods(impl, asking)) {
        if (auto* c = class_of(os, *m, name)) found.push_back(c);
    }
    if (found.size() == 1) return found.front();
    if (found.size() > 1) {
        std::string list;
        for (const auto* c : found) list += (list.empty() ? "" : ", ") + c->mod_id;
        error = trf("%s is a component of several mods: %s; name it with its mod (%s/%s)", name.c_str(), list.c_str(),
                    found.front()->mod_id.c_str(), name.c_str());
    }
    return nullptr;
}

reflect::ValueType field_type(const reflect::Kind kind, const reflect::Scalar scalar, const std::uint8_t arity,
                              std::vector<std::pair<std::int64_t, std::string>> choices) {
    reflect::ValueType t;
    t.kind = kind;
    t.scalar = scalar;
    t.arity = arity;
    t.choices = std::move(choices);
    t.get = [](const void* p) -> reflect::Value { return *static_cast<const reflect::Value*>(p); };
    std::vector<std::string> names;
    for (const auto& [_, n] : t.choices) names.push_back(n);
    t.set = [kind, names](void* p, const reflect::Value& value) -> bool {
        auto& held = *static_cast<reflect::Value*>(p);
        switch (kind) {
        case reflect::Kind::boolean:
            if (!std::holds_alternative<bool>(value)) return false;
            held = value;
            return true;
        case reflect::Kind::integer:
        case reflect::Kind::object: {
            if (kind == reflect::Kind::object && std::holds_alternative<std::monostate>(value)) {
                held = std::int64_t{0};
                return true;
            }
            std::int64_t whole = 0;
            if (!reflect::detail::to_whole(value, whole)) return false;
            if (kind == reflect::Kind::object && whole < 0) return false;
            held = whole;
            return true;
        }
        case reflect::Kind::real: {
            double real = 0.0;
            if (!reflect::detail::to_real(value, real)) return false;
            held = real;
            return true;
        }
        case reflect::Kind::text:
        case reflect::Kind::asset:
            if (!std::holds_alternative<std::string>(value)) return false;
            held = value;
            return true;
        case reflect::Kind::choice: {
            const auto* s = std::get_if<std::string>(&value);
            if (!s || std::find(names.begin(), names.end(), *s) == names.end()) return false;
            held = value;
            return true;
        }
        case reflect::Kind::vector:
            if (!std::holds_alternative<reflect::Vector>(value)) return false;
            held = value;
            return true;
        default: return false;
        }
    };
    return t;
}

std::string text_field(lua_State* l, const int table, const char* key) {
    lua_rawgetfield(l, table, key);
    std::string out = lua_type(l, -1) == LUA_TSTRING ? lua_tostring(l, -1) : "";
    lua_pop(l, 1);
    return out;
}

std::optional<double> number_field(lua_State* l, const int table, const char* key) {
    lua_rawgetfield(l, table, key);
    std::optional<double> out;
    if (lua_type(l, -1) == LUA_TNUMBER) out = lua_tonumber(l, -1);
    lua_pop(l, 1);
    return out;
}

const char* own_members[] = {"Object", "Car", "Type", "Enabled", "FieldChanged", "Base", "Id", "GetTable", "Set", "Emit"};

bool finish_class(ModHost::Impl& impl, ObjectState& os, ClassData& c, lua_State* l, std::string& error);

// One field of COMPONENT.Fields (its spec at the top of `l`) as a member.
bool add_field(lua_State* l, ClassData& c, const std::string& name, std::string& error) {
    const int spec = lua_gettop(l);
    const auto where = c.name + ".Fields." + name;
    if (!lua_istable(l, spec)) {
        error = trf("%s: a table { Default = ... } expected", where.c_str());
        return false;
    }
    if (!std::isupper(static_cast<unsigned char>(name[0])) || pascal_case(snake_case(name)) != name || !class_name_ok(name)) {
        error = trf("%s: a field's name is in PascalCase (Open, HalfAngle)", where.c_str());
        return false;
    }
    for (const char* own : own_members) {
        if (name == own) {
            error = trf("%s: the name is the component's own member", where.c_str());
            return false;
        }
    }
    const auto snake = snake_case(name);
    if (c.type.find(snake)) {
        error = trf("%s: already a field of its base", where.c_str());
        return false;
    }
    reflect::Member m;
    m.name = snake;
    const auto label = text_field(l, spec, "Label");
    m.meta.label = c.texts.emplace_back(label.empty() ? name : label);
    if (const auto unit = text_field(l, spec, "Unit"); !unit.empty()) m.meta.unit = c.texts.emplace_back(unit);
    m.meta.min = number_field(l, spec, "Min");
    m.meta.max = number_field(l, spec, "Max");
    const auto asset = text_field(l, spec, "Asset");
    const auto kind_given = text_field(l, spec, "Kind");
    // Replicated: true, "Others", "Initial"; "Owner" and "Crew" (a car's)
    // are nobody's for a world object.
    Sent sent = Sent::no;
    lua_rawgetfield(l, spec, "Replicated");
    if (lua_isboolean(l, -1)) {
        sent = lua_toboolean(l, -1) ? Sent::always : Sent::no;
    } else if (lua_type(l, -1) == LUA_TSTRING) {
        const std::string r = lua_tostring(l, -1);
        if (r == "Others") sent = Sent::always;
        else if (r == "Initial") sent = Sent::initial;
        else if (r != "Owner" && r != "Crew") {
            lua_pop(l, 1);
            error = trf("%s: Replicated is true, \"Owner\", \"Others\", \"Initial\" or \"Crew\"", where.c_str());
            return false;
        }
    } else if (!lua_isnil(l, -1)) {
        lua_pop(l, 1);
        error = trf("%s: Replicated is true, \"Owner\", \"Others\", \"Initial\" or \"Crew\"", where.c_str());
        return false;
    }
    lua_pop(l, 1);
    m.meta.replicated = sent != Sent::no;
    m.meta.initial = sent == Sent::initial;
    std::vector<std::pair<std::int64_t, std::string>> choices;
    lua_rawgetfield(l, spec, "Choices");
    if (lua_istable(l, -1)) {
        for (int k = 1;; ++k) {
            lua_rawgeti(l, -1, k);
            if (lua_isnil(l, -1)) {
                lua_pop(l, 1);
                break;
            }
            if (lua_type(l, -1) != LUA_TSTRING) {
                lua_pop(l, 2);
                error = trf("%s: Choices is a list of texts", where.c_str());
                return false;
            }
            choices.emplace_back(k - 1, lua_tostring(l, -1));
            lua_pop(l, 1);
        }
    }
    lua_pop(l, 1);
    // The kind by Default's.
    reflect::Value value;
    reflect::ValueType type;
    lua_rawgetfield(l, spec, "Default");
    double v3[3]{};
    const auto range_ok = [&](const double x) {
        return (!m.meta.min || x >= *m.meta.min) && (!m.meta.max || x <= *m.meta.max);
    };
    bool fits = true;
    if (kind_given == "object") {
        type = field_type(reflect::Kind::object, reflect::Scalar::u64, 1, {});
        value = std::int64_t{0};
        if (lua_type(l, -1) == LUA_TNUMBER) value = static_cast<std::int64_t>(lua_tonumber(l, -1));
    } else if (lua_isboolean(l, -1)) {
        type = field_type(reflect::Kind::boolean, reflect::Scalar::none, 1, {});
        value = lua_toboolean(l, -1) != 0;
    } else if (lua_type(l, -1) == LUA_TNUMBER) {
        const double x = lua_tonumber(l, -1);
        fits = std::isfinite(x) && range_ok(x);
        if (kind_given == "integer") {
            type = field_type(reflect::Kind::integer, reflect::Scalar::i64, 1, {});
            fits = fits && std::floor(x) == x;
            value = static_cast<std::int64_t>(x);
        } else {
            type = field_type(reflect::Kind::real, reflect::Scalar::f64, 1, {});
            value = x;
        }
    } else if (lua_type(l, -1) == LUA_TSTRING) {
        const std::string s = lua_tostring(l, -1);
        if (!choices.empty()) {
            type = field_type(reflect::Kind::choice, reflect::Scalar::none, 1, choices);
            fits = std::any_of(choices.begin(), choices.end(), [&](const auto& ch) { return ch.second == s; });
        } else {
            type = field_type(asset.empty() ? reflect::Kind::text : reflect::Kind::asset, reflect::Scalar::none, 1, {});
        }
        value = s;
    } else if (const float* f = lua_tovector(l, -1)) {
        type = field_type(reflect::Kind::vector, reflect::Scalar::f32, 3, {});
        value = reflect::Vector{f[0], f[1], f[2], 0.0};
        fits = range_ok(f[0]) && range_ok(f[1]) && range_ok(f[2]);
    } else if (to_vector(l, -1, v3)) {
        // A position: a Vector, kept in doubles.
        type = field_type(reflect::Kind::vector, reflect::Scalar::f64, 3, {});
        value = reflect::Vector{v3[0], v3[1], v3[2], 0.0};
    } else {
        lua_pop(l, 1);
        error = trf("%s: Default is true or false, a number, a text, a vector or a Vector (Kind = \"object\" for an object's id)", where.c_str());
        return false;
    }
    lua_pop(l, 1);
    if (!fits) {
        error = trf("%s: Default does not fit its Min, Max or Choices", where.c_str());
        return false;
    }
    if (!asset.empty()) m.meta.asset = c.texts.emplace_back(asset);
    m.type = std::move(type);
    const std::size_t index = c.type.members.size();
    m.address = [index](const void* p) -> void* { return &static_cast<LuauComponent*>(const_cast<void*>(p))->values[index]; };
    c.type.members.push_back(std::move(m));
    c.defaults.push_back(std::move(value));
    return true;
}

// A Luau value as the files have it: true and false, numbers, texts, a
// vector or a Vector as [x, y, z], a table as a list (1..n) or by its
// texts' keys. Nothing for what a file cannot hold.
std::optional<json5::Value> file_value(lua_State* l, const int index, const int depth = 0) {
    json5::Value out;
    double v3[3]{};
    switch (lua_type(l, index)) {
    case LUA_TBOOLEAN:
        out.kind = json5::Kind::boolean;
        out.boolean = lua_toboolean(l, index) != 0;
        return out;
    case LUA_TNUMBER:
        if (!std::isfinite(lua_tonumber(l, index))) return std::nullopt;
        out.kind = json5::Kind::number;
        out.number = lua_tonumber(l, index);
        return out;
    case LUA_TSTRING: {
        std::size_t length = 0;
        const char* text = lua_tolstring(l, index, &length);
        out.kind = json5::Kind::string;
        out.string.assign(text, length);
        return out;
    }
    case LUA_TVECTOR: {
        const float* f = lua_tovector(l, index);
        out.kind = json5::Kind::array;
        for (int k = 0; k < 3; ++k) {
            auto& item = out.items.emplace_back();
            item.kind = json5::Kind::number;
            item.number = static_cast<double>(f[k]);
        }
        return out;
    }
    case LUA_TUSERDATA:
        if (!to_vector(l, index, v3)) return std::nullopt;
        out.kind = json5::Kind::array;
        for (const double x : v3) {
            auto& item = out.items.emplace_back();
            item.kind = json5::Kind::number;
            item.number = x;
        }
        return out;
    case LUA_TTABLE: {
        if (depth >= 8) return std::nullopt;
        const int table = lua_absindex(l, index);
        if (const int n = lua_objlen(l, table); n > 0) {
            out.kind = json5::Kind::array;
            for (int k = 1; k <= n; ++k) {
                lua_rawgeti(l, table, k);
                auto item = file_value(l, -1, depth + 1);
                lua_pop(l, 1);
                if (!item) return std::nullopt;
                out.items.push_back(std::move(*item));
            }
            return out;
        }
        out.kind = json5::Kind::object;
        lua_pushnil(l);
        while (lua_next(l, table) != 0) {
            if (lua_type(l, -2) == LUA_TSTRING) {
                if (auto item = file_value(l, -1, depth + 1)) out.members.emplace_back(lua_tostring(l, -2), std::move(*item));
            }
            lua_pop(l, 1);
        }
        std::sort(out.members.begin(), out.members.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        return out;
    }
    default: return std::nullopt;
    }
}

// The class's Migrate(self, fields, from) for the members of an older
// Version (a scene's file, a reload): `fields` has them by their Luau names
// as the file had them (a vector as { x, y, z }); it changes the table or
// gives another. Without a Migrate, or when it fails (told as the mod's
// error), the members stay: read by their names.
void migrate_class(ModHost::Impl& impl, const ClassData& c, json5::Value& members, const int from) {
    Mod* mod = c.mod < impl.keyed.size() ? impl.keyed[c.mod] : nullptr;
    if (!mod || mod->retired || !mod->thread) return;
    lua_State* t = mod->thread;
    const int top = lua_gettop(t);
    lua_rawcheckstack(t, 8);
    for (const ClassData* k = &c; k; k = k->base) {
        lua_getref(t, k->table);
        lua_rawgetfield(t, -1, "Migrate");
        lua_remove(t, -2);
        if (lua_isfunction(t, -1)) break;
        lua_pop(t, 1);
    }
    if (lua_gettop(t) == top) return;
    lua_getref(t, c.table);
    lua_createtable(t, 0, static_cast<int>(members.members.size()));
    for (const auto& [name, value] : members.members) {
        if (name == "version") continue;
        push_json5(t, value);
        lua_setfield(t, -2, pascal_case(name).c_str());
    }
    const int kept = lua_ref(t, -1);
    lua_pushinteger(t, from);
    std::string error;
    if (!impl.call(*mod, t, 3, 1, impl.limits.call_ops, error)) {
        lua_unref(t, kept);
        lua_settop(t, top);
        impl.report_error(*mod, c.name + ".Migrate: " + error);
        return;
    }
    if (!lua_istable(t, -1)) {
        lua_pop(t, 1);
        lua_getref(t, kept);
    }
    lua_unref(t, kept);
    auto made = file_value(t, -1);
    lua_settop(t, top);
    if (!made || made->kind != json5::Kind::object) {
        // An empty table reads as a list: no fields, the defaults.
        if (!made || !made->items.empty()) return;
        made->kind = json5::Kind::object;
    }
    for (auto& [name, value] : made->members) name = snake_case(name);
    members = std::move(*made);
}

// The class's table read: its Label, Version, Base, Fields, Relevance,
// Radius and NetRate. Done once, when it is first used or its mod has run
// its main files.
bool finish_class(ModHost::Impl& impl, ObjectState& os, ClassData& c, lua_State* l, std::string& error) {
    if (c.finished) return true;
    if (c.finishing) {
        error = trf("%s: its Base leads back to it", c.name.c_str());
        return false;
    }
    c.finishing = true;
    struct Done {
        ClassData& c;
        ~Done() { c.finishing = false; }
    } done{c};
    lua_getref(l, c.table);
    const int table = lua_gettop(l);
    const auto fail = [&](std::string why) {
        lua_settop(l, table - 1);
        error = std::move(why);
        return false;
    };
    c.label = text_field(l, table, "Label");
    if (const auto v = number_field(l, table, "Version")) {
        if (*v < 1 || std::floor(*v) != *v) return fail(trf("%s.Version: a whole number from 1", c.name.c_str()));
        c.version = static_cast<int>(*v);
    }
    if (const auto r = text_field(l, table, "Relevance"); !r.empty()) {
        if (r != "Always" && r != "Near" && r != "Owner" && r != "Crew")
            return fail(trf("%s.Relevance: \"Always\", \"Near\", \"Owner\" or \"Crew\"", c.name.c_str()));
        c.relevance = r;
    }
    if (const auto r = number_field(l, table, "Radius")) {
        if (!(*r >= 0.0)) return fail(trf("%s.Radius: metres, 0 or more", c.name.c_str()));
        c.radius = *r;
    }
    if (const auto r = number_field(l, table, "NetRate")) {
        if (!(*r >= 0.0)) return fail(trf("%s.NetRate: changes a second, 0 or more", c.name.c_str()));
        c.net_rate = *r;
    }
    // Base: its fields first, its methods under the class's.
    if (const auto base_name = text_field(l, table, "Base"); !base_name.empty()) {
        Mod* own = impl.keyed.at(c.mod);
        std::string why;
        ClassData* base = base_name.find('/') == std::string::npos ? class_of(os, *own, base_name) : nullptr;
        if (!base) base = resolve_class(impl, os, base_name, own, why);
        if (!base) return fail(trf("%s.Base: no component class %s%s", c.name.c_str(), base_name.c_str(), why.empty() ? "" : (": " + why).c_str()));
        if (!finish_class(impl, os, *base, l, why)) return fail(why);
        c.base = base;
        c.type.members = base->type.members;
        c.defaults = base->defaults;
    }
    lua_rawgetfield(l, table, "Fields");
    if (lua_istable(l, -1)) {
        const int fields = lua_gettop(l);
        std::vector<std::string> names;
        lua_pushnil(l);
        while (lua_next(l, fields) != 0) {
            lua_pop(l, 1);
            if (lua_type(l, -1) != LUA_TSTRING) return fail(trf("%s.Fields: its keys are the fields' names", c.name.c_str()));
            names.emplace_back(lua_tostring(l, -1));
        }
        std::sort(names.begin(), names.end());
        for (const auto& name : names) {
            lua_rawgetfield(l, fields, name.c_str());
            if (!add_field(l, c, name, error)) {
                lua_settop(l, table - 1);
                return false;
            }
            lua_pop(l, 1);
            // A method of the same name would never be reached.
            lua_rawgetfield(l, table, name.c_str());
            const bool method = lua_isfunction(l, -1);
            lua_pop(l, 1);
            if (method) return fail(trf("%s: %s is a field and a method", c.name.c_str(), name.c_str()));
        }
    } else if (!lua_isnil(l, -1)) {
        return fail(trf("%s.Fields: a table name → { Default = ... }", c.name.c_str()));
    }
    lua_settop(l, table - 1);
    c.type.name = c.name;
    // Its Version in the files; an older one's members through its Migrate.
    // "Version" is the class's own at any version: a field so named would
    // be lost with the mod's first update.
    c.type.version = c.version;
    if (c.type.find("version")) return fail(trf("%s: Version is the class's version (COMPONENT.Version): a field cannot have this name", c.name.c_str()));
    if (c.version > 1) {
        auto* host = &impl;
        const auto* self = &c;
        c.type.migrate = [host, self](json5::Value& members, const int from) { migrate_class(*host, *self, members, from); };
    }
    c.finished = true;
    // components.Types() and Describe() know it while its version runs.
    if (const auto* live = impl.find(c.mod_id); live && live->key == c.mod) impl.host->add_type(c.type, c.name);
    return true;
}

// The class's function `name` (its own, else its base's) pushed: false none.
bool push_method(lua_State* l, const ClassData& c, const char* name) {
    for (const ClassData* k = &c; k; k = k->base) {
        lua_getref(l, k->table);
        lua_rawgetfield(l, -1, name);
        lua_remove(l, -2);
        if (lua_isfunction(l, -1)) return true;
        lua_pop(l, 1);
    }
    return false;
}

// The class's value under `key` (its base's next) pushed: false none.
bool push_class_value(lua_State* l, const ClassData& c, const std::string_view key) {
    const std::string k(key);
    for (const ClassData* at = &c; at; at = at->base) {
        lua_getref(l, at->table);
        lua_rawgetfield(l, -1, k.c_str());
        lua_remove(l, -2);
        if (!lua_isnil(l, -1)) return true;
        lua_pop(l, 1);
    }
    return false;
}

// --- objects and components ------------------------------------------------------------

void touch(ObjectState& os, const scene::ObjectId id, std::uint64_t ObjectInfo::*what = nullptr) {
    auto& info = os.info[id];
    info.revision = ++os.revision;
    if (what) info.*what = info.revision;
    os.dirty.insert(id);
}

std::uint64_t add_component(ModHost::Impl& impl, ObjectState& os, scene::Object& object, scene::Component& component) {
    (void)impl;
    const auto id = ++os.next_component;
    auto& ci = os.components[id];
    ci.id = id;
    ci.component = &component;
    ci.object = object.id();
    ci.made = ci.revision = ++os.revision;
    ci.fields.assign(component.type().members.size(), ci.made);
    if (luau(&component)) {
        os.to_start.push_back(id);
    } else {
        ci.started = true;
    }
    os.ids[&component] = id;
    os.ticking_dirty = true;
    return id;
}

ComponentInfo* component_info(ObjectState& os, const std::uint64_t id) {
    const auto it = os.components.find(id);
    return it == os.components.end() ? nullptr : &it->second;
}

ComponentInfo* component_of(ObjectState& os, const scene::Component& c) {
    const auto it = os.ids.find(&c);
    return it == os.ids.end() ? nullptr : component_info(os, it->second);
}

scene::Object* live_object(ObjectState& os, const scene::ObjectId id) {
    auto* o = os.scene.find(id);
    if (!o) return nullptr;
    const auto it = os.info.find(id);
    return it != os.info.end() && it->second.dying ? nullptr : o;
}

// Its component of that type (not being removed); null none.
scene::Component* find_component(ObjectState& os, const scene::Object& o, const reflect::TypeInfo* type, const std::string& name) {
    for (const auto& c : o.components()) {
        if (type ? &c->type() != type : c->type_name() != name) continue;
        const auto* ci = component_of(os, *c);
        if (ci && ci->dying) continue;
        return c.get();
    }
    return nullptr;
}

// A component made for `asking` by its type's name, its fields' defaults:
// null and `error` when there is no such type.
std::unique_ptr<scene::Component> make_component(ModHost::Impl& impl, ObjectState& os, lua_State* l, const std::string& name,
                                                 const Mod* asking, std::string& error) {
    if (const auto* type = engine_type(os, name)) {
        if (type->name == "Transform") {
            error = tr("every object has its Transform: set Position and Rotation instead");
            return nullptr;
        }
        return os.registry.make(name);
    }
    auto* c = resolve_class(impl, os, name, asking, error);
    if (!c) {
        if (error.empty()) error = trf("no component type %s", name.c_str());
        return nullptr;
    }
    if (!finish_class(impl, os, *c, l, error)) return nullptr;
    return std::make_unique<LuauComponent>(*c);
}

// The components given to Create or Add (type → { Field = value }) made and
// their fields set, checked; raises on `l` when one does not fit.
void fill_fields(lua_State* l, ModHost::Impl& impl, scene::Component& c, const int fields) {
    if (lua_isnoneornil(l, fields)) return;
    luaL_checktype(l, fields, LUA_TTABLE);
    const std::string owner(c.type_name());
    lua_pushnil(l);
    while (lua_next(l, fields) != 0) {
        if (lua_type(l, -2) != LUA_TSTRING) raise(l, trf("%s: its fields are named by texts", owner.c_str()));
        const std::string key = lua_tostring(l, -2);
        const auto* member = impl.field(c.type(), key);
        if (!member || member->read_only) raise(l, trf("%s has no field %s", owner.c_str(), key.c_str()));
        const auto value = field_value(l, lua_gettop(l), *member, owner);
        if (!member->set(c.data(), value)) raise(l, trf("%s.%s: the value does not fit", owner.c_str(), key.c_str()));
        lua_pop(l, 1);
    }
}

void push_object(lua_State* l, ModHost::Impl& impl, const scene::ObjectId id) {
    impl.host->push_handle(l, os_of(impl).object_kind, id);
}

void push_component(lua_State* l, ModHost::Impl& impl, const std::uint64_t id) {
    impl.host->push_handle(l, os_of(impl).component_kind, id);
}

// The object at `index` of `l` (a handle of this side's objects), alive.
scene::Object& check_object(lua_State* l, ModHost::Impl& impl, const int index) {
    auto& os = os_of(impl);
    const auto* h = to_handle(l, index);
    if (!h || h->kind != os.object_kind) luaL_typeerror(l, index, "Object");
    auto* o = live_object(os, h->id);
    if (!o) raise(l, trf("Object %llu: the object is deleted", static_cast<unsigned long long>(h->id)));
    return *o;
}

// A change of `object` asked for by the mod running on `l`: a command on
// the server (permission "world"); a player's own object changed at once
// (its command done straight away); the server's object at a player: an error.
// A car's component of the mod's own class (stage 5): its fields its own.
bool car_own(ObjectState& os, const ComponentInfo& ci, const Mod& mod) {
    const auto it = os.info.find(ci.object);
    const auto* lc = luau(ci.component);
    return it != os.info.end() && it->second.car && lc && lc->klass->mod_id == mod.id();
}

Mod& changer(lua_State* l, ModHost::Impl& impl, const scene::Object* object, const char* what, bool& own, const ComponentInfo* component = nullptr) {
    auto& os = os_of(impl);
    Mod* mod = impl.mod_of(l);
    if (!mod) raise(l, trf("%s: used outside a mod", what));
    own = impl.side == Side::client;
    if (own && object && !os.info[object->id()].view) raise(l, trf("%s: the object is the server's: ask the server through net", what));
    if (!own && !mod->source.manifest.has(Permission::world) && !(component && car_own(os, *component, *mod)))
        raise(l, trf("the mod has no permission '%s' (mod.json5)", to_string(Permission::world)));
    return *mod;
}

Outcome apply_change(ModHost::Impl& impl, ObjectState& os, Change& change);

void ask(lua_State* l, ModHost::Impl& impl, Mod& mod, const bool own, Command command, std::shared_ptr<Change> change) {
    CommandRecord extra;
    extra.payload = change;
    impl.push_command(l, mod, std::move(command), std::move(extra));
    if (!own) return;
    auto& r = impl.commands.back();
    if (!r.decided) impl.decide(r, apply_change(impl, os_of(impl), *change));
}

std::string object_label(const scene::Object& o) {
    return o.name.empty() ? trf("object %llu", static_cast<unsigned long long>(o.id())) : trf("object %s", o.name.c_str());
}

// Marks the object and its subtree dying: Destroying and Destroy come at
// the next slot or frame, then it goes.
void doom(ObjectState& os, scene::Object& o) {
    auto& info = os.info[o.id()];
    if (info.dying) return;
    info.dying = true;
    for (auto* child : o.children()) doom(os, *child);
}

// --- the cars' components (stage 5, §6.4) -----------------------------------------------

constexpr double cars_every_s = 0.25; // the server's cars looked at, unless the trains were read anyway

// A name as levels and files write it: lower case, no '_' (a car's file is
// read lower-cased: "door_lamp/doorlamp", "Blink" and "blink" alike).
std::string folded(const std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        if (c != '_') out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

// Told to the journal once (every car of a type says the same).
void say_once(ModHost::Impl& impl, ObjectState& os, const std::string& text) {
    if (os.said.size() >= 4096 || !os.said.insert(text).second) return;
    impl.write(LogLevel::warning, text);
}

const char* level_name(const int level) {
    switch (level) {
    case 1: return "pack";
    case 2: return "definition";
    case 3: return "consist";
    default: return "instance";
    }
}

// A car component's class by the name a level gives: a mod's in full or
// short, without case; null and `error` (empty: no running mod has it).
ClassData* car_class(ModHost::Impl& impl, ObjectState& os, const std::string& given, std::string& error) {
    const auto slash = given.find('/');
    const auto mod_part = slash == std::string::npos ? std::string() : folded(given.substr(0, slash));
    const auto short_part = folded(slash == std::string::npos ? given : given.substr(slash + 1));
    std::vector<ClassData*> found;
    for (const auto& m : impl.mods) {
        if (m->retired || m->state == ModState::failed) continue;
        if (slash != std::string::npos && folded(m->id()) != mod_part) continue;
        const auto it = os.classes.find(m->key);
        if (it == os.classes.end()) continue;
        for (const auto& [name, c] : it->second) {
            if (folded(name) == short_part) found.push_back(c.get());
        }
    }
    if (found.size() == 1) return found.front();
    if (found.size() > 1) {
        std::string list;
        for (const auto* c : found) list += (list.empty() ? "" : ", ") + c->name;
        error = trf("%s is a component of several mods: %s; name it with its mod", given.c_str(), list.c_str());
    }
    return nullptr;
}

// A field's value from a level's text ("2", "red", "1.45 3.1 0", "true");
// false when it does not fit the field.
bool text_value(const reflect::Member& member, const std::string& text, reflect::Value& out) {
    const auto& type = member.type;
    const auto number = [&text](double& v) {
        const char* begin = text.c_str();
        char* end = nullptr;
        v = std::strtod(begin, &end);
        while (end && *end && std::isspace(static_cast<unsigned char>(*end))) ++end;
        return end != begin && end && *end == 0 && std::isfinite(v);
    };
    const auto in_range = [&member](const double v) {
        return !(member.meta.min && v < *member.meta.min) && !(member.meta.max && v > *member.meta.max);
    };
    switch (type.kind) {
    case reflect::Kind::boolean: {
        const auto f = folded(text);
        if (f == "true" || f == "1" || f == "yes") out = true;
        else if (f == "false" || f == "0" || f == "no") out = false;
        else return false;
        return true;
    }
    case reflect::Kind::integer:
    case reflect::Kind::object: {
        double v = 0.0;
        if (!number(v) || std::floor(v) != v || !in_range(v)) return false;
        out = static_cast<std::int64_t>(v);
        return true;
    }
    case reflect::Kind::real: {
        double v = 0.0;
        if (!number(v) || !in_range(v)) return false;
        out = v;
        return true;
    }
    case reflect::Kind::text:
    case reflect::Kind::asset: out = text; return true;
    case reflect::Kind::choice:
        for (const auto& [_, name] : type.choices) {
            if (folded(name) == folded(text)) {
                out = name;
                return true;
            }
        }
        return false;
    case reflect::Kind::vector: {
        reflect::Vector v{};
        std::size_t k = 0;
        const char* at = text.c_str();
        while (*at) {
            while (*at && (std::isspace(static_cast<unsigned char>(*at)) || *at == ',')) ++at;
            if (!*at) break;
            char* end = nullptr;
            const double x = std::strtod(at, &end);
            if (end == at || !std::isfinite(x) || k >= v.size()) return false;
            v[k++] = x;
            at = end;
        }
        if (k != type.arity) return false;
        out = v;
        return true;
    }
    default: return false;
    }
}

// The fields a level wrote (folded name → as written, its value) set on a
// new component; one that does not fit told once and left at its default.
void set_text_fields(ModHost::Impl& impl, ObjectState& os, LuauComponent& c, const std::map<std::string, std::pair<std::string, std::string>>& fields,
                     const CarInfo& info) {
    for (const auto& [key, written] : fields) {
        const reflect::Member* member = nullptr;
        for (const auto& m : c.klass->type.members) {
            if (folded(m.name) == key) member = &m;
        }
        if (!member || member->read_only) {
            say_once(impl, os, trf("mods: %s: %s has no field %s (its components' levels)", info.file.c_str(), c.klass->name.c_str(), written.first.c_str()));
            continue;
        }
        reflect::Value value;
        if (!text_value(*member, written.second, value) || !member->set(c.data(), value))
            say_once(impl, os, trf("mods: %s: %s.%s: \"%s\" does not fit; its default is kept", info.file.c_str(), c.klass->name.c_str(),
                                   pascal_case(member->name).c_str(), written.second.c_str()));
    }
}

// A car's component on a hidden object of its own, at the car: its id.
std::uint64_t make_car_object(ModHost::Impl& impl, ObjectState& os, const std::uint64_t car, CarInfo& info, std::unique_ptr<scene::Component> component) {
    const std::string type(component->type_name());
    auto& o = os.scene.create(type, nullptr);
    auto& oi = os.info[o.id()];
    oi.car = car;
    oi.view = false;
    if (const auto* c = slot_car(impl, car); c && c->place && c->place->position)
        o.transform().position = glm::dvec3(c->place->position->x, c->place->position->y, c->place->position->z);
    add_component(impl, os, o, o.transform());
    auto& added = o.add(std::move(component));
    const auto id = add_component(impl, os, o, added);
    touch(os, o.id(), &ObjectInfo::structure);
    oi.meta = oi.revision;
    info.objects[type] = o.id();
    return id;
}

// A car's levels resolved (§6.4): 1 → 3 from what the world gave, the
// instance's commands over them; per type the latest level that adds or
// removes it decides, each field the latest level that sets it. Those it
// should have and has not are made (a class that came later too).
void resolve_car(ModHost::Impl& impl, ObjectState& os, const std::uint64_t car, CarInfo& info) {
    struct Planned {
        ClassData* klass = nullptr;
        int level = 0;
        bool present = false;
        std::map<std::string, std::pair<std::string, std::string>> fields;
    };
    std::map<std::string, Planned> plan;
    std::set<std::pair<int, std::string>> named;
    auto specs = info.specs;
    std::stable_sort(specs.begin(), specs.end(), [](const CarComponentSpec& a, const CarComponentSpec& b) { return a.level < b.level; });
    for (const auto& spec : specs) {
        std::string error;
        auto* c = car_class(impl, os, spec.type, error);
        if (!c) {
            say_once(impl, os, error.empty() ? trf("mods: %s: no mod has the car component %s (its %s level); it comes when one does", info.file.c_str(),
                                                   spec.type.c_str(), level_name(spec.level))
                                             : trf("mods: %s: %s", info.file.c_str(), error.c_str()));
            continue;
        }
        auto& p = plan[c->name];
        p.klass = c;
        if (spec.act != CarComponentSpec::Act::set && !named.insert({spec.level, c->name}).second)
            say_once(impl, os, trf("mods: %s: its %s level names %s twice; the later wins", info.file.c_str(), level_name(spec.level), c->name.c_str()));
        if (spec.act == CarComponentSpec::Act::remove) {
            p.present = false;
            p.level = spec.level;
            p.fields.clear();
            continue;
        }
        if (spec.act == CarComponentSpec::Act::add) {
            p.present = true;
            p.level = spec.level;
        }
        for (const auto& [name, value] : spec.fields) p.fields[folded(name)] = {name, value};
    }
    for (const auto& [name, present] : info.instance) {
        auto& p = plan[name];
        if (!p.klass) {
            std::string ignored;
            p.klass = car_class(impl, os, name, ignored);
        }
        p.present = present;
        p.level = 4;
    }
    for (auto& [name, p] : plan) {
        if (!p.klass || p.level == 0) continue;
        info.levels[name] = p.level;
        if (!p.present || info.objects.contains(name)) continue;
        std::string error;
        if (!finish_class(impl, os, *p.klass, impl.main, error)) {
            say_once(impl, os, trf("mods: %s: %s", info.file.c_str(), error.c_str()));
            continue;
        }
        auto component = std::make_unique<LuauComponent>(*p.klass);
        set_text_fields(impl, os, *component, p.fields, info);
        make_car_object(impl, os, car, info, std::move(component));
    }
}

// The server's slot: the cars on the track looked at (a new one's levels
// resolved, a gone one's components destroyed), again when classes came,
// the components' places; at a player his replicas' places.
void cars_slot(ModHost::Impl& impl, ObjectState& os) {
    if (!impl.world_data) return;
    if (impl.side == Side::client) {
        if (os.cars.empty()) return;
        for (auto& [car, info] : os.cars) {
            const auto* c = slot_car(impl, car);
            if (!c || !c->place || !c->place->position) continue;
            for (const auto& [_, id] : info.objects) {
                if (auto* o = os.scene.find(id)) o->transform().position = glm::dvec3(c->place->position->x, c->place->position->y, c->place->position->z);
            }
        }
        return;
    }
    bool classes = false;
    for (const auto& [_, by_name] : os.classes) classes = classes || !by_name.empty();
    if (!classes && os.cars.empty()) return;
    const bool recheck = os.cars_epoch != os.classes_epoch;
    if (!recheck && !slot_trains_read(impl) && os.clock - os.cars_read_at < cars_every_s) return;
    os.cars_read_at = os.clock;
    os.cars_epoch = os.classes_epoch;
    for (auto& [_, info] : os.cars) info.seen = false;
    for (const auto& train : slot_trains(impl)) {
        for (const auto& car : train.cars) {
            auto [it, fresh] = os.cars.try_emplace(car.id);
            auto& info = it->second;
            info.seen = true;
            if (fresh || !info.asked) {
                info.asked = true;
                info.specs = impl.world_data->car_components(car);
                info.file = car.file.empty() ? trf("car %llu", static_cast<unsigned long long>(car.id)) : car.file;
            }
            if ((fresh || recheck || !info.resolved) && (!info.specs.empty() || !info.instance.empty())) resolve_car(impl, os, car.id, info);
            info.resolved = true;
            if (!car.place || !car.place->position || info.objects.empty()) continue;
            const glm::dvec3 at(car.place->position->x, car.place->position->y, car.place->position->z);
            for (const auto& [_, id] : info.objects) {
                if (auto* o = os.scene.find(id)) o->transform().position = at;
            }
        }
    }
    for (auto it = os.cars.begin(); it != os.cars.end();) {
        if (it->second.seen) {
            ++it;
            continue;
        }
        for (const auto& [_, id] : it->second.objects) {
            if (auto* o = os.scene.find(id)) doom(os, *o);
        }
        it = os.cars.erase(it);
    }
}

// A car's component of that class's name, alive; null none.
ComponentInfo* car_component(ObjectState& os, const CarInfo* info, const std::string& type) {
    if (!info) return nullptr;
    const auto at = info->objects.find(type);
    if (at == info->objects.end()) return nullptr;
    auto* o = live_object(os, at->second);
    if (!o) return nullptr;
    for (const auto& c : o->components()) {
        if (c.get() == &o->transform()) continue;
        auto* ci = component_of(os, *c);
        if (ci && !ci->dying) return ci;
    }
    return nullptr;
}

Outcome apply_change(ModHost::Impl& impl, ObjectState& os, Change& change) {
    using What = Change::What;
    const auto stale = [](const std::string& why) { return Outcome{.ok = false, .refusal = Refusal::stale, .reason = why}; };
    if (change.what == What::create) {
        if (!change.mod.empty() && os.asked[change.mod] > 0) --os.asked[change.mod];
        scene::Object* parent = nullptr;
        if (change.parent) {
            parent = live_object(os, change.parent);
            if (!parent) return stale(tr("its parent is deleted"));
        }
        auto& o = os.scene.create(change.name, parent);
        auto& info = os.info[o.id()];
        info.mod = change.mod;
        info.view = impl.side == Side::client;
        info.tags = std::move(change.tags);
        if (!change.mod.empty()) ++os.counts[change.mod];
        if (change.position) o.transform().position = *change.position;
        if (change.rotation) o.transform().rotation = *change.rotation;
        add_component(impl, os, o, o.transform());
        for (auto& made : change.made) {
            auto& c = o.add(std::move(made));
            if (!component_of(os, c)) add_component(impl, os, o, c);
        }
        change.made.clear();
        touch(os, o.id(), &ObjectInfo::structure);
        info.meta = info.revision;
        return Outcome{.result_kind = "Object", .result = o.id()};
    }
    if (change.what == What::car_add || change.what == What::car_remove) {
        const auto car = os.cars.find(change.car);
        if (car == os.cars.end()) return stale(tr("the car is not on the track"));
        auto& info = car->second;
        if (change.what == What::car_add) {
            const std::string type(change.made.front()->type_name());
            if (car_component(os, &info, type))
                return Outcome{.ok = false, .refusal = Refusal::rule, .reason = trf("the car has a %s already", type.c_str())};
            const auto id = make_car_object(impl, os, change.car, info, std::move(change.made.front()));
            change.made.clear();
            info.instance[type] = true;
            info.levels[type] = 4;
            return Outcome{.result_kind = "Component", .result = id};
        }
        auto* ci = car_component(os, &info, change.text);
        if (!ci) return Outcome{.ok = false, .refusal = Refusal::rule, .reason = trf("the car has no %s", change.text.c_str())};
        info.instance[change.text] = false;
        info.levels[change.text] = 4;
        if (auto* o = os.scene.find(ci->object)) doom(os, *o);
        return {};
    }
    auto* o = live_object(os, change.object);
    if (!o) return stale(tr("the object is deleted"));
    switch (change.what) {
    case What::destroy:
        doom(os, *o);
        return {};
    case What::add: {
        auto& made = change.made.front();
        if (find_component(os, *o, &made->type(), {}))
            return Outcome{.ok = false, .refusal = Refusal::rule, .reason = trf("%s has a %s already", object_label(*o).c_str(), std::string(made->type_name()).c_str())};
        auto& c = o->add(std::move(made));
        change.made.clear();
        const auto id = add_component(impl, os, *o, c);
        touch(os, o->id(), &ObjectInfo::structure);
        os.queued.push_back({.what = Queued::What::changed, .object = o->id(), .name = std::string(c.type_name())});
        return Outcome{.result_kind = "Component", .result = id};
    }
    case What::remove: {
        auto* c = find_component(os, *o, nullptr, change.text);
        if (!c) return Outcome{.ok = false, .refusal = Refusal::rule, .reason = trf("%s has no %s", object_label(*o).c_str(), change.text.c_str())};
        component_of(os, *c)->dying = true;
        os.ticking_dirty = true;
        touch(os, o->id(), &ObjectInfo::structure);
        return {};
    }
    case What::tag:
    case What::untag: {
        auto& tags = os.info[o->id()].tags;
        const auto at = std::find(tags.begin(), tags.end(), change.text);
        if (change.what == What::tag && at == tags.end()) tags.push_back(change.text);
        if (change.what == What::untag && at != tags.end()) tags.erase(at);
        touch(os, o->id(), &ObjectInfo::meta);
        return {};
    }
    case What::enable:
    case What::set: {
        auto* ci = component_info(os, change.component);
        if (!ci || ci->dying) return stale(tr("the component is removed"));
        if (change.what == What::enable) {
            if (ci->enabled != change.flag) {
                ci->enabled = change.flag;
                ci->enabled_revision = ++os.revision;
                touch(os, o->id());
            }
            return {};
        }
        for (auto& [member, value] : change.fields) {
            const auto old = member->get(ci->component->data());
            if (!member->set(ci->component->data(), value))
                return Outcome{.ok = false, .refusal = Refusal::rule, .reason = trf("%s.%s: the value does not fit", std::string(ci->component->type_name()).c_str(), pascal_case(member->name).c_str())};
            impl.kinds[static_cast<std::size_t>(os.component_kind)].changed(ci->id, *member, old);
        }
        return {};
    }
    default: return {};
    }
}

// --- handles ------------------------------------------------------------------------

// Somebody listens to the object's Changed (h.Changed was read).
bool changed_heard(ModHost::Impl& impl, ObjectState& os, const scene::ObjectId id) {
    return !impl.described_events.empty() && impl.described_event(os.object_kind, id, *os.changed, false) != 0;
}

// Object.Changed fired with the component's type.
void fire_changed(ModHost::Impl& impl, ObjectState& os, const scene::ObjectId id, const std::string& type) {
    impl.fire_described(os.object_kind, id, os.changed, [&type](lua_State* t) {
        lua_pushlstring(t, type.data(), type.size());
        return 1;
    });
}

// The engine's members of an object's handle; its events (Changed,
// Destroying) and its methods come by its description (object_view).
int object_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    auto& os = os_of(impl);
    auto* o = os.scene.find(id);
    if (!o) return 0;
    if (key == "Parent") {
        if (o->parent()) push_object(l, impl, o->parent()->id());
        else lua_pushnil(l);
        return 1;
    }
    if (key == "Transform") {
        push_component(l, impl, os.ids.at(&o->transform()));
        return 1;
    }
    if (key == "Visual") {
        if (impl.side != Side::client) raise(l, tr("Visual is the player's (CLIENT): the server does not draw"));
        impl.host->push_handle(l, os.visual_kind, id);
        return 1;
    }
    return 0;
}

// The type named at `index` for Get, Has, Remove: the engine's or a mod's.
const reflect::TypeInfo* named_type(lua_State* l, ModHost::Impl& impl, const int index, std::string& name) {
    auto& os = os_of(impl);
    name = luaL_checkstring(l, index);
    if (const auto* t = engine_type(os, name)) return t;
    std::string error;
    auto* c = resolve_class(impl, os, name, impl.mod_of(l), error);
    if (!c && !error.empty()) raise(l, error);
    if (!c) return nullptr;
    if (!finish_class(impl, os, *c, l, error)) raise(l, error);
    return &c->type;
}

// An object's methods as the host binds them (object_view describes them:
// they take and give handles and tables, which values do not carry), in
// the order of object_methods.
const char* const object_methods[] = {"children", "get", "has", "add", "remove", "destroy", "add_tag", "remove_tag", "has_tag", "tags"};

int object_call(lua_State* l, ModHost::Impl& impl, const int method) {
    auto& os = os_of(impl);
    auto& o = check_object(l, impl, 1);
    switch (method) {
    case 0: { // Children
        lua_createtable(l, static_cast<int>(o.children().size()), 0);
        int n = 0;
        for (auto* child : o.children()) {
            if (os.info[child->id()].dying) continue;
            push_object(l, impl, child->id());
            lua_rawseti(l, -2, ++n);
        }
        return 1;
    }
    case 1:   // Get
    case 2: { // Has
        std::string type_name;
        const auto* type = named_type(l, impl, 2, type_name);
        auto* c = type ? find_component(os, o, type, {}) : nullptr;
        if (method == 2) {
            lua_pushboolean(l, c != nullptr);
        } else if (c) {
            push_component(l, impl, os.ids.at(c));
        } else {
            lua_pushnil(l);
        }
        return 1;
    }
    case 3: { // Add(type, fields?)
        bool own = false;
        Mod& mod = changer(l, impl, &o, "Object:Add", own);
        const std::string type_name = luaL_checkstring(l, 2);
        std::string error;
        auto made = make_component(impl, os, l, type_name, &mod, error);
        if (!made) raise(l, trf("Object:Add: %s", error.c_str()));
        fill_fields(l, impl, *made, 3);
        auto change = std::make_shared<Change>();
        change->what = Change::What::add;
        change->object = o.id();
        const std::string full(made->type_name());
        change->made.push_back(std::move(made));
        ask(l, impl, mod, own,
            Command{.phase = 1, .kind = "object.add", .target = "Object " + std::to_string(o.id()) + " component " + full,
                    .label = trf("%s: its %s", object_label(o).c_str(), full.c_str())},
            change);
        return 1;
    }
    case 4: { // Remove(type)
        bool own = false;
        Mod& mod = changer(l, impl, &o, "Object:Remove", own);
        std::string type_name;
        const auto* type = named_type(l, impl, 2, type_name);
        if (type && type->name == "Transform") raise(l, tr("Object:Remove: the Transform is every object's own"));
        auto change = std::make_shared<Change>();
        change->what = Change::What::remove;
        change->object = o.id();
        change->text = type ? type->name : type_name;
        ask(l, impl, mod, own,
            Command{.phase = 1, .kind = "object.remove", .target = "Object " + std::to_string(o.id()) + " component " + change->text,
                    .label = trf("%s: its %s", object_label(o).c_str(), change->text.c_str())},
            change);
        return 1;
    }
    case 5: { // Destroy
        bool own = false;
        Mod& mod = changer(l, impl, &o, "Object:Destroy", own);
        auto change = std::make_shared<Change>();
        change->what = Change::What::destroy;
        change->object = o.id();
        ask(l, impl, mod, own, Command{.phase = 1, .kind = "object.destroy", .target = "Object " + std::to_string(o.id()), .label = object_label(o)},
            change);
        return 1;
    }
    case 6:   // AddTag
    case 7: { // RemoveTag
        bool own = false;
        Mod& mod = changer(l, impl, &o, method == 6 ? "Object:AddTag" : "Object:RemoveTag", own);
        const std::string tag = luaL_checkstring(l, 2);
        if (tag.empty() || tag.size() > 64) raise(l, tr("a tag is a text of 1 to 64 bytes"));
        auto change = std::make_shared<Change>();
        change->what = method == 6 ? Change::What::tag : Change::What::untag;
        change->object = o.id();
        change->text = tag;
        ask(l, impl, mod, own,
            Command{.phase = 1, .kind = "object.tag", .target = "Object " + std::to_string(o.id()) + " tag " + tag,
                    .label = trf("%s: the tag %s", object_label(o).c_str(), tag.c_str())},
            change);
        return 1;
    }
    case 8: { // HasTag
        const std::string tag = luaL_checkstring(l, 2);
        const auto& tags = os.info[o.id()].tags;
        lua_pushboolean(l, std::find(tags.begin(), tags.end(), tag) != tags.end());
        return 1;
    }
    case 9: { // Tags
        const auto& tags = os.info[o.id()].tags;
        lua_createtable(l, static_cast<int>(tags.size()), 0);
        int n = 0;
        for (const auto& t : tags) {
            lua_pushlstring(l, t.data(), t.size());
            lua_rawseti(l, -2, ++n);
        }
        return 1;
    }
    default: return -1;
    }
}

int component_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    auto& os = os_of(impl);
    auto* ci = component_info(os, id);
    if (!ci) return 0;
    const auto info = os.info.find(ci->object);
    const std::uint64_t car = info == os.info.end() ? 0 : info->second.car;
    if (key == "Object" || key == "Car") {
        // A car's (stage 5): the car, its object hidden; a world object's has no Car.
        if (car) impl.host->push_handle(l, car_kind(impl), car);
        else if (key == "Object") push_object(l, impl, ci->object);
        else lua_pushnil(l);
        return 1;
    }
    if (key == "Type") {
        const auto name = ci->component->type_name();
        lua_pushlstring(l, name.data(), name.size());
        return 1;
    }
    if (key == "Enabled") {
        lua_pushboolean(l, ci->enabled);
        return 1;
    }
    auto* lc = luau(ci->component);
    if (!lc) return 0;
    if (key == "Base") {
        if (lc->klass->base) lua_getref(l, lc->klass->base->table);
        else lua_pushnil(l);
        return 1;
    }
    // A declared field: the fields' way (§4.2, step 3).
    if (impl.field(lc->klass->type, key)) return 0;
    return push_class_value(l, *lc->klass, key) ? 1 : 0;
}

// Component:Set and Component:Emit, bound to their description
// (component_view); a mod's class's own functions after them (component_call).
int component_method(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const bool set) {
    auto& os = os_of(impl);
    auto* ci = component_info(os, id);
    if (!ci) raise(l, tr("the component is removed"));
    if (set) {
        auto* o = live_object(os, ci->object);
        if (!o || ci->dying) raise(l, tr("the component is removed"));
        bool own = false;
        Mod& mod = changer(l, impl, o, "Component:Set", own, ci);
        luaL_checktype(l, 2, LUA_TTABLE);
        auto change = std::make_shared<Change>();
        change->what = Change::What::set;
        change->object = o->id();
        change->component = id;
        const std::string owner(ci->component->type_name());
        const auto& type = ci->component == &o->transform() ? os.transform_type : ci->component->type();
        lua_pushnil(l);
        while (lua_next(l, 2) != 0) {
            if (lua_type(l, -2) != LUA_TSTRING) raise(l, trf("%s: its fields are named by texts", owner.c_str()));
            const std::string key = lua_tostring(l, -2);
            const auto* member = impl.field(type, key);
            if (!member || member->read_only) raise(l, trf("%s has no field %s", owner.c_str(), key.c_str()));
            change->fields.emplace_back(member, field_value(l, lua_gettop(l), *member, owner));
            lua_pop(l, 1);
        }
        ask(l, impl, mod, own,
            Command{.phase = 1, .kind = "component.set", .target = "Component " + std::to_string(id) + " set",
                    .label = trf("%s of %s", owner.c_str(), object_label(*o).c_str())},
            change);
        return 1;
    }
    {
        // A word to its mod's code on the server (components.Emitted, the next
        // slot); at a player the description's side refuses it before.
        const auto* lc = luau(ci->component);
        Mod* mod = impl.mod_of(l);
        if (!lc || !mod || lc->klass->mod_id != mod->id()) raise(l, tr("Component:Emit: only its class's mod emits its words"));
        const std::string word = luaL_checkstring(l, 2);
        if (word.empty() || word.size() > 64) raise(l, tr("Component:Emit: a word is a text of 1 to 64 bytes"));
        const int count = lua_gettop(l) - 2;
        if (count > 16) raise(l, tr("Component:Emit: 16 values at most"));
        auto& n = os.emits[mod->key];
        if (n >= impl.limits.emits) raise(l, trf("Component:Emit: %zu a tick at most", impl.limits.emits));
        ++n;
        lua_createtable(l, count, 1);
        for (int k = 0; k < count; ++k) {
            lua_pushvalue(l, 3 + k);
            lua_rawseti(l, -2, k + 1);
        }
        lua_pushnumber(l, count);
        lua_setfield(l, -2, "n");
        const int values = lua_ref(l, -1);
        lua_pop(l, 1);
        os.words.push_back({.mod = mod->key, .component = id, .name = word, .values = values});
        return 0;
    }
}

// A mod's class's own functions (c:Toggle()).
int component_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    auto& os = os_of(impl);
    auto* ci = component_info(os, id);
    if (!ci) return -1;
    auto* lc = luau(ci->component);
    if (!lc) return -1;
    const std::string method(name);
    if (!push_method(l, *lc->klass, method.c_str())) return -1;
    lua_insert(l, 1);
    lua_call(l, lua_gettop(l) - 1, LUA_MULTRET);
    return lua_gettop(l);
}

bool component_set(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    auto& os = os_of(impl);
    if (key != "Enabled") return false;
    auto* ci = component_info(os, id);
    if (!ci) return false;
    auto* o = live_object(os, ci->object);
    if (!o || ci->dying) raise(l, tr("the component is removed"));
    bool own = false;
    Mod& mod = changer(l, impl, o, "Component.Enabled", own, ci);
    luaL_checktype(l, 3, LUA_TBOOLEAN);
    auto change = std::make_shared<Change>();
    change->what = Change::What::enable;
    change->object = o->id();
    change->component = id;
    change->flag = lua_toboolean(l, 3) != 0;
    const std::string owner(ci->component->type_name());
    ask(l, impl, mod, own,
        Command{.phase = 1, .kind = "component.enable", .target = "Component " + std::to_string(id) + " enabled",
                .label = trf("%s of %s", owner.c_str(), object_label(*o).c_str())},
        change);
    lua_pop(l, 1); // writing gives no command back
    return true;
}

// --- world's functions ------------------------------------------------------------------

std::vector<scene::Object*> live_objects(ObjectState& os) {
    std::vector<scene::Object*> out;
    for (auto* o : os.scene.ordered()) {
        const auto& info = os.info[o->id()];
        if (!info.dying && !info.car) out.push_back(o);
    }
    return out;
}

void push_objects(lua_State* l, ModHost::Impl& impl, const std::vector<scene::Object*>& objects) {
    lua_createtable(l, static_cast<int>(objects.size()), 0);
    int n = 0;
    for (auto* o : objects) {
        push_object(l, impl, o->id());
        lua_rawseti(l, -2, ++n);
    }
}

int world_find(lua_State* l) {
    auto& impl = impl_of(l);
    const double id = luaL_checknumber(l, 1);
    if (id >= 1 && id <= static_cast<double>(scene::max_object_id) && std::floor(id) == id && live_object(os_of(impl), static_cast<scene::ObjectId>(id)) &&
        !os_of(impl).info[static_cast<scene::ObjectId>(id)].car)
        push_object(l, impl, static_cast<scene::ObjectId>(id));
    else
        lua_pushnil(l);
    return 1;
}

int world_find_by_name(lua_State* l) {
    auto& impl = impl_of(l);
    const std::string name = luaL_checkstring(l, 1);
    auto all = live_objects(os_of(impl));
    std::erase_if(all, [&](const scene::Object* o) { return o->name != name; });
    push_objects(l, impl, all);
    return 1;
}

int world_with_tag(lua_State* l) {
    auto& impl = impl_of(l);
    auto& os = os_of(impl);
    const std::string tag = luaL_checkstring(l, 1);
    auto all = live_objects(os);
    std::erase_if(all, [&](const scene::Object* o) {
        const auto& tags = os.info[o->id()].tags;
        return std::find(tags.begin(), tags.end(), tag) == tags.end();
    });
    push_objects(l, impl, all);
    return 1;
}

int world_with_component(lua_State* l) {
    auto& impl = impl_of(l);
    auto& os = os_of(impl);
    std::string name;
    const auto* type = named_type(l, impl, 1, name);
    auto all = live_objects(os);
    std::erase_if(all, [&](const scene::Object* o) { return !type || !find_component(os, *o, type, {}); });
    push_objects(l, impl, all);
    return 1;
}

int world_in_radius(lua_State* l) {
    auto& impl = impl_of(l);
    double p[3]{};
    if (!to_vector(l, 1, p)) luaL_typeerror(l, 1, "Vector");
    const double radius = luaL_checknumber(l, 2);
    auto all = live_objects(os_of(impl));
    std::erase_if(all, [&](const scene::Object* o) {
        const auto at = scene::world_pose(*o).position;
        const double dx = at.x - p[0], dy = at.y - p[1], dz = at.z - p[2];
        return !(dx * dx + dy * dy + dz * dz <= radius * radius);
    });
    push_objects(l, impl, all);
    return 1;
}

// world.Create(name, options?): Parent, Position (a Vector), Rotation (a
// vector, degrees), Tags, Components (type → its fields).
int world_create(lua_State* l) {
    auto& impl = impl_of(l);
    auto& os = os_of(impl);
    bool own = false;
    Mod& mod = changer(l, impl, nullptr, "world.Create", own);
    const std::string name = luaL_checkstring(l, 1);
    if (name.size() > 256) raise(l, tr("world.Create: a name of 256 bytes at most"));
    auto change = std::make_shared<Change>();
    change->what = Change::What::create;
    change->mod = mod.id();
    change->name = name;
    if (!lua_isnoneornil(l, 2)) {
        luaL_checktype(l, 2, LUA_TTABLE);
        lua_rawgetfield(l, 2, "Parent");
        if (!lua_isnil(l, -1)) {
            const auto& parent = check_object(l, impl, lua_gettop(l));
            if (own && !os.info[parent.id()].view) {
                // A player's own object under one of the server's: allowed (it goes with it).
            }
            change->parent = parent.id();
        }
        lua_pop(l, 1);
        lua_rawgetfield(l, 2, "Position");
        if (!lua_isnil(l, -1)) {
            double p[3]{};
            if (!to_vector(l, -1, p) || !std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]))
                raise(l, tr("world.Create: Position is a Vector"));
            change->position = glm::dvec3(p[0], p[1], p[2]);
        }
        lua_pop(l, 1);
        lua_rawgetfield(l, 2, "Rotation");
        if (!lua_isnil(l, -1)) {
            const float* r = lua_tovector(l, -1);
            if (!r) raise(l, tr("world.Create: Rotation is a vector of degrees"));
            change->rotation = glm::quat(glm::radians(glm::vec3(r[0], r[1], r[2])));
        }
        lua_pop(l, 1);
        lua_rawgetfield(l, 2, "Tags");
        if (lua_istable(l, -1)) {
            for (int k = 1;; ++k) {
                lua_rawgeti(l, -1, k);
                if (lua_isnil(l, -1)) {
                    lua_pop(l, 1);
                    break;
                }
                if (lua_type(l, -1) != LUA_TSTRING || lua_objlen(l, -1) == 0 || lua_objlen(l, -1) > 64) raise(l, tr("a tag is a text of 1 to 64 bytes"));
                change->tags.emplace_back(lua_tostring(l, -1));
                lua_pop(l, 1);
            }
        }
        lua_pop(l, 1);
        lua_rawgetfield(l, 2, "Components");
        if (!lua_isnil(l, -1)) {
            luaL_checktype(l, -1, LUA_TTABLE);
            const int components = lua_gettop(l);
            std::vector<std::string> names;
            lua_pushnil(l);
            while (lua_next(l, components) != 0) {
                lua_pop(l, 1);
                if (lua_type(l, -1) != LUA_TSTRING) raise(l, tr("world.Create: Components is a table type → its fields"));
                names.emplace_back(lua_tostring(l, -1));
            }
            std::sort(names.begin(), names.end());
            for (const auto& type_name : names) {
                std::string error;
                auto made = make_component(impl, os, l, type_name, &mod, error);
                if (!made) raise(l, trf("world.Create: %s", error.c_str()));
                lua_rawgetfield(l, components, type_name.c_str());
                fill_fields(l, impl, *made, lua_gettop(l));
                lua_pop(l, 1);
                change->made.push_back(std::move(made));
            }
        }
        lua_pop(l, 1);
    }
    // §1.6: a mod's world objects, 10 000 (those asked this tick counted).
    const auto had = os.counts[mod.id()] + os.asked[mod.id()];
    Command command{.phase = 1, .kind = "object.create", .target = "world.create " + std::to_string(++os.creates),
                    .label = trf("object %s", name.c_str())};
    if (had >= objects_most) {
        CommandRecord extra;
        impl.push_command(l, mod, std::move(command), std::move(extra));
        auto& r = impl.commands.back();
        if (!r.decided)
            impl.decide(r, {.ok = false, .refusal = Refusal::limit, .reason = trf("mod %s: %zu world objects at most", mod.id().c_str(), objects_most)});
        return 1;
    }
    if (!own) ++os.asked[mod.id()];
    ask(l, impl, mod, own, std::move(command), change);
    return 1;
}

// --- the slot's and the frame's events ----------------------------------------------------

Mod* running_mod(ModHost::Impl& impl, const ClassData& c) {
    Mod* mod = c.mod < impl.keyed.size() ? impl.keyed[c.mod] : nullptr;
    if (!mod || mod->retired || mod->state != ModState::running || !mod->thread || !mod->started) return nullptr;
    return mod;
}

// A component's method called as its class's mod: self, then what `push` gives.
bool call_method(ModHost::Impl& impl, ObjectState& os, const ComponentInfo& ci, const char* name, const std::function<int(lua_State*)>& push = {},
                 int results = 0) {
    auto* lc = luau(ci.component);
    if (!lc) return false;
    Mod* mod = running_mod(impl, *lc->klass);
    if (!mod) return false;
    lua_State* t = mod->thread;
    if (!push_method(t, *lc->klass, name)) return false;
    impl.host->push_handle(t, os.component_kind, ci.id);
    const int n = 1 + (push ? push(t) : 0);
    std::string error;
    if (!impl.call(*mod, t, n, results, impl.limits.call_ops, error)) {
        impl.report_error(*mod, error);
        return false;
    }
    return true;
}

void remove_component(ModHost::Impl& impl, ObjectState& os, const std::uint64_t id) {
    auto* ci = component_info(os, id);
    if (!ci) return;
    if (ci->remote) os.remote.erase(ci->remote);
    auto* o = os.scene.find(ci->object);
    scene::Component* c = ci->component;
    os.ids.erase(c);
    os.components.erase(id);
    forget_handle(impl, os.component_kind, id);
    if (o && c != &o->transform()) o->remove(*c);
    os.ticking_dirty = true;
}

void destroy_now(ModHost::Impl& impl, ObjectState& os, scene::Object& o) {
    // Children first; their Destroying came with the parent's.
    const std::vector<scene::Object*> children(o.children().begin(), o.children().end());
    for (auto* child : children) destroy_now(impl, os, *child);
    std::vector<std::uint64_t> ids;
    for (const auto& c : o.components()) {
        if (const auto it = os.ids.find(c.get()); it != os.ids.end()) ids.push_back(it->second);
    }
    for (const auto id : ids) remove_component(impl, os, id);
    const auto id = o.id();
    if (const auto it = os.info.find(id); it != os.info.end()) {
        if (const auto car = it->second.car ? os.cars.find(it->second.car) : os.cars.end(); car != os.cars.end()) {
            std::erase_if(car->second.objects, [id](const auto& e) { return e.second == id; });
            if (impl.side == Side::client && car->second.objects.empty()) os.cars.erase(car);
        }
        if (!it->second.mod.empty()) {
            auto& n = os.counts[it->second.mod];
            if (n > 0) --n;
        }
        if (impl.side == Side::server && !it->second.view) os.gone.push_back(id);
        os.info.erase(it);
    }
    os.dirty.erase(id);
    forget_handle(impl, os.object_kind, id);
    forget_handle(impl, os.visual_kind, id);
    if (!o.parent() || os.scene.find(o.parent()->id())) os.scene.destroy(o);
}

void destroy_with_callbacks(ModHost::Impl& impl, ObjectState& os, scene::Object& o) {
    // Destroying for it and its subtree, each component's Destroy, then gone.
    std::vector<scene::Object*> all;
    std::function<void(scene::Object&)> walk = [&](scene::Object& x) {
        all.push_back(&x);
        for (auto* c : x.children()) walk(*c);
    };
    walk(o);
    for (auto* x : all) {
        impl.fire_described(os.object_kind, x->id(), os.destroying, [](lua_State*) { return 0; });
        for (const auto& c : x->components()) {
            if (const auto* ci = component_of(os, *c); ci && ci->started) call_method(impl, os, *ci, "Destroy");
        }
    }
    if (os.scene.find(o.id())) destroy_now(impl, os, o);
}

// What the server sent, applied (a player's frame).
void apply_received(ModHost::Impl& impl, ObjectState& os, const std::string& body);

} // namespace

void objects_events(ModHost::Impl& impl) {
    auto& os = os_of(impl);
    os.asked.clear();
    os.emits.clear();
    // A player's: the server's objects as it sent them.
    if (impl.side == Side::client) {
        if (std::exchange(os.server_gone, false)) {
            os.received.clear();
            for (auto* o : os.scene.ordered()) {
                if (!os.info[o->id()].view) doom(os, *o);
            }
        }
        while (!os.received.empty()) {
            const auto body = std::move(os.received.front());
            os.received.pop_front();
            apply_received(impl, os, body);
        }
    }
    // The cars' components (stage 5): new cars' made, gone ones' destroyed.
    cars_slot(impl, os);
    // The new components' Start.
    for (const auto id : std::exchange(os.to_start, {})) {
        auto* ci = component_info(os, id);
        if (!ci || ci->started || ci->dying) continue;
        ci->started = true;
        call_method(impl, os, *ci, "Start");
    }
    // FieldChanged and Changed, in the order they were made.
    for (auto& q : std::exchange(os.queued, {})) {
        if (q.what == Queued::What::changed) {
            if (os.info.contains(q.object)) fire_changed(impl, os, q.object, q.name);
            continue;
        }
        auto* ci = component_info(os, q.component);
        if (!ci || ci->dying) continue;
        const auto* lc = luau(ci->component);
        const reflect::Member* member = nullptr;
        if (lc) member = impl.field(lc->klass->type, q.name);
        const auto push_old = [&](lua_State* t) {
            if (member) push_value(t, *member, q.old, {});
            else lua_pushnil(t);
        };
        if (ci->started)
            call_method(impl, os, *ci, "FieldChanged", [&](lua_State* t) {
                lua_pushlstring(t, q.name.data(), q.name.size());
                push_old(t);
                return 2;
            });
        impl.fire_described(os.component_kind, ci->id, os.field_changed, [&](lua_State* t) {
            lua_pushlstring(t, q.name.data(), q.name.size());
            push_old(t);
            return 2;
        });
        // Its handlers may have removed it.
        if (ci = component_info(os, q.component); ci && os.info.contains(ci->object))
            fire_changed(impl, os, ci->object, std::string(ci->component->type_name()));
    }
    // The components' words (Component:Emit) to their mods' code.
    for (auto& w : std::exchange(os.words, {})) {
        Mod* mod = w.mod < impl.keyed.size() ? impl.keyed[w.mod] : nullptr;
        if (mod && mod->retired) mod = impl.find(mod->id()); // a reload's new version takes them
        const auto event = mod ? os.emitted_events.find(mod->key) : os.emitted_events.end();
        if (event != os.emitted_events.end() && component_info(os, w.component)) {
            impl.fire(event->second, [&](lua_State* t) {
                impl.host->push_handle(t, os.component_kind, w.component);
                lua_pushlstring(t, w.name.data(), w.name.size());
                lua_getref(t, w.values);
                lua_getfield(t, -1, "n");
                const int n = static_cast<int>(lua_tonumber(t, -1));
                lua_pop(t, 1);
                for (int k = 1; k <= n; ++k) lua_rawgeti(t, -k, k);
                lua_remove(t, -n - 1);
                return 2 + n;
            });
        }
        lua_unref(impl.main, w.values);
    }
    // Components removed: their Destroy, then gone.
    std::vector<std::uint64_t> removed;
    for (const auto& [id, ci] : os.components) {
        if (ci.dying) removed.push_back(id);
    }
    std::sort(removed.begin(), removed.end());
    for (const auto id : removed) {
        auto* ci = component_info(os, id);
        if (!ci) continue;
        if (ci->started) call_method(impl, os, *ci, "Destroy");
        const auto object = ci->object;
        const std::string type(ci->component->type_name());
        remove_component(impl, os, id);
        if (os.info.contains(object)) fire_changed(impl, os, object, type);
    }
    // Objects destroyed: the roots of what dies (a child goes with its parent).
    std::vector<scene::ObjectId> roots;
    for (auto* o : os.scene.ordered()) {
        const auto it = os.info.find(o->id());
        if (it == os.info.end() || !it->second.dying) continue;
        const auto parent = o->parent() ? os.info.find(o->parent()->id()) : os.info.end();
        if (parent != os.info.end() && parent->second.dying) continue;
        roots.push_back(o->id());
    }
    for (const auto id : roots) {
        if (auto* o = os.scene.find(id)) destroy_with_callbacks(impl, os, *o);
    }
}

void objects_tick(ModHost::Impl& impl, const double dt) {
    auto& os = os_of(impl);
    if (os.ticking_dirty) {
        os.ticking_dirty = false;
        os.ticking.clear();
        for (const auto& [id, ci] : os.components) {
            const auto* lc = luau(ci.component);
            if (!lc || ci.dying) continue;
            Mod* mod = running_mod(impl, *lc->klass);
            if (!mod) continue;
            if (!push_method(mod->thread, *lc->klass, "Tick")) continue;
            lua_pop(mod->thread, 1);
            os.ticking.push_back(id);
        }
        // The mods in the load order, each one's in the order they were made.
        std::sort(os.ticking.begin(), os.ticking.end(), [&](const std::uint64_t a, const std::uint64_t b) {
            const auto ma = luau(os.components[a].component)->klass->mod;
            const auto mb = luau(os.components[b].component)->klass->mod;
            const auto oa = impl.keyed[ma] ? impl.keyed[ma]->index : 0;
            const auto ob = impl.keyed[mb] ? impl.keyed[mb]->index : 0;
            return oa != ob ? oa < ob : a < b;
        });
    }
    const auto list = os.ticking;
    const auto tick = ++os.ticks;
    std::vector<CarInfo*> cars;
    constexpr double alpha = 1.0 / 64.0;
    for (const auto id : list) {
        auto* ci = component_info(os, id);
        if (!ci || ci->dying || !ci->enabled || !ci->started) continue;
        auto* o = live_object(os, ci->object);
        if (!o || !o->active_in_hierarchy()) continue;
        Mod* mod = running_mod(impl, *luau(ci->component)->klass);
        if (!mod) continue;
        // The mod's limits a tick or a frame (§1.6), as for time.Step and time.Frame.
        if (impl.side == Side::server && mod->tick_ops > impl.limits.tick_most_ops) continue;
        if (impl.side == Side::client && mod->throttled && impl.frames % 2 == 1) continue;
        // A car's (stage 5, §1.6): over its time on average its components skip this tick.
        CarInfo* car = nullptr;
        if (const auto c = os.info[ci->object].car) {
            const auto it = os.cars.find(c);
            if (it != os.cars.end()) car = &it->second;
        }
        if (car && car->ticked != tick) {
            car->ticked = tick;
            car->spent_ops = 0.0;
            car->skipping = car->average_ops > impl.limits.car_tick_ops;
            if (car->skipping) {
                ++car->skipped;
                car->average_ops *= 1.0 - alpha;
            } else {
                cars.push_back(car);
            }
        }
        if (car && car->skipping) continue;
        const std::uint64_t began = impl.ops;
        call_method(impl, os, *ci, "Tick", [dt](lua_State* t) {
            lua_pushnumber(t, dt);
            return 1;
        });
        if (car) car->spent_ops += static_cast<double>(impl.ops - began);
    }
    for (auto* car : cars) car->average_ops += (car->spent_ops - car->average_ops) * alpha;
}

std::optional<Outcome> objects_apply(ModHost::Impl& impl, CommandRecord& record) {
    if (!record.payload) return std::nullopt;
    const auto& kind = record.command.kind;
    if (!kind.starts_with("object.") && !kind.starts_with("component.") && !kind.starts_with("car.")) return std::nullopt;
    return apply_change(impl, os_of(impl), *std::static_pointer_cast<Change>(record.payload));
}

// --- replication: the server's objects at the players ------------------------------------

namespace {

json5::Value jnumber(const double v) {
    json5::Value out;
    out.kind = json5::Kind::number;
    out.number = v;
    return out;
}

json5::Value jtext(const std::string_view s) {
    json5::Value out;
    out.kind = json5::Kind::string;
    out.string = s;
    return out;
}

json5::Value jbool(const bool b) {
    json5::Value out;
    out.kind = json5::Kind::boolean;
    out.boolean = b;
    return out;
}

json5::Value jobject() {
    json5::Value out;
    out.kind = json5::Kind::object;
    return out;
}

json5::Value jarray() {
    json5::Value out;
    out.kind = json5::Kind::array;
    return out;
}

// An object's root's relevance: not sent ("Owner"), always, or within a radius.
struct Relevance {
    bool sent = true;
    double radius = 0.0; // 0: always
};

Relevance relevance_of(const scene::Object& o) {
    const scene::Object* root = &o;
    while (root->parent()) root = root->parent();
    Relevance r;
    for (const auto& c : root->components()) {
        const auto* lc = luau(c.get());
        if (!lc) continue;
        const auto& k = *lc->klass;
        if (k.relevance == "Owner" || k.relevance == "Crew") r.sent = false;
        if (k.relevance == "Near") r.radius = std::max(r.radius, k.radius > 0.0 ? k.radius : near_default);
    }
    return r;
}

// A car's component (stage 5, §6.4): "Always"; "Near" within its radius of
// the car; "Owner" the train's owners; "Crew" its crew. Any of its classes'.
bool car_relevant(ModHost::Impl& impl, const scene::Object& o, const std::uint64_t car, const PlayerData& player, const bool had) {
    const TrainData* train = nullptr;
    const auto* c = slot_car(impl, car, &train);
    for (const auto& component : o.components()) {
        // What is set for the car alone: whoever reads the car reads it.
        if (component->type_name() == "CarDataSet") return true;
        const auto* lc = luau(component.get());
        if (!lc) continue;
        const auto& k = *lc->klass;
        if (k.relevance == "Owner") {
            if (train && std::find(train->owners.begin(), train->owners.end(), player.id) != train->owners.end()) return true;
            continue;
        }
        if (k.relevance == "Crew") {
            if (train && std::any_of(train->crew.begin(), train->crew.end(), [&player](const CrewMemberData& m) { return m.player == player.id; }))
                return true;
            continue;
        }
        if (k.relevance == "Near") {
            if (!player.position) return true;
            const auto pose = scene::world_pose(o).position;
            const Point at = c && c->place && c->place->position ? *c->place->position : Point{pose.x, pose.y, pose.z};
            const double reach = (k.radius > 0.0 ? k.radius : near_default) * (had ? 1.1 : 1.0);
            const double dx = at.x - player.position->x, dz = at.z - player.position->z;
            if (dx * dx + dz * dz <= reach * reach) return true;
            continue;
        }
        return true;
    }
    return false;
}

bool relevant(ModHost::Impl& impl, ObjectState& os, const scene::Object& o, const PlayerData& player, const bool had) {
    {
        const scene::Object* root = &o;
        while (root->parent()) root = root->parent();
        if (const auto car = os.info[root->id()].car) return car_relevant(impl, *root, car, player, had);
    }
    const auto r = relevance_of(o);
    if (!r.sent) return false;
    if (r.radius <= 0.0 || !player.position) return true;
    const scene::Object* root = &o;
    while (root->parent()) root = root->parent();
    const auto at = scene::world_pose(*root).position;
    const double dx = at.x - player.position->x, dz = at.z - player.position->z;
    const double reach = had ? r.radius * 1.1 : r.radius; // a margin before it goes
    return dx * dx + dz * dz <= reach * reach;
}

// What a player is sent of a component: by its description, the fields
// marked replicated (the engine's types and the mods' classes alike) —
// all of them when it is new to him, else those changed after `since`.
json5::Value fields_of(const ComponentInfo& ci, const std::uint64_t since, const bool whole) {
    return reflect::replicated_to_json5(ci.component->type(), ci.component->data(), whole,
                                        [&](const std::size_t member) { return member >= ci.fields.size() || ci.fields[member] > since; });
}

// The object's record for a player who has it at revision `since` (0: not at all).
json5::Value record_of(ObjectState& os, const scene::Object& o, const std::uint64_t since) {
    const auto& info = os.info[o.id()];
    const bool whole = since == 0;
    auto rec = jobject();
    rec.members.emplace_back("i", jnumber(static_cast<double>(o.id())));
    if (whole) rec.members.emplace_back("w", jbool(true));
    if (whole || info.meta > since) {
        if (info.car) rec.members.emplace_back("car", jnumber(static_cast<double>(info.car)));
        rec.members.emplace_back("n", jtext(o.name));
        rec.members.emplace_back("a", jbool(o.active));
        rec.members.emplace_back("p", jnumber(o.parent() ? static_cast<double>(o.parent()->id()) : 0.0));
        auto tags = jarray();
        for (const auto& t : info.tags) tags.items.push_back(jtext(t));
        rec.members.emplace_back("t", std::move(tags));
    }
    auto list = jarray();
    auto changed = jarray();
    for (const auto& c : o.components()) {
        const auto* ci = component_of(os, *c);
        if (!ci || ci->dying || dynamic_cast<const scene::Unknown*>(c.get())) continue;
        list.items.push_back(jnumber(static_cast<double>(ci->id)));
        const bool fresh = whole || ci->made > since;
        if (!fresh && ci->revision <= since && ci->enabled_revision <= since) continue;
        auto entry = jobject();
        entry.members.emplace_back("i", jnumber(static_cast<double>(ci->id)));
        if (fresh) entry.members.emplace_back("t", jtext(c->type_name()));
        if (fresh || ci->enabled_revision > since) entry.members.emplace_back("e", jbool(ci->enabled));
        auto f = fields_of(*ci, since, fresh);
        if (!f.members.empty()) entry.members.emplace_back("f", std::move(f));
        if (entry.members.size() > 1 || fresh) changed.items.push_back(std::move(entry));
    }
    if (whole || info.structure > since) rec.members.emplace_back("l", std::move(list));
    if (!changed.items.empty()) rec.members.emplace_back("c", std::move(changed));
    return rec;
}

void send_player(ObjectState& os, const std::uint64_t player, std::vector<json5::Value>& records, std::vector<scene::ObjectId>& gone) {
    while (!records.empty() || !gone.empty()) {
        auto body = jobject();
        auto o = jarray();
        std::size_t bytes = 0;
        std::size_t taken = 0;
        while (taken < records.size() && (bytes < body_most || taken == 0)) {
            bytes += json5::write(records[taken]).size();
            o.items.push_back(std::move(records[taken]));
            ++taken;
        }
        records.erase(records.begin(), records.begin() + static_cast<std::ptrdiff_t>(taken));
        if (!o.items.empty()) body.members.emplace_back("o", std::move(o));
        if (records.empty() && !gone.empty()) {
            auto g = jarray();
            for (const auto id : gone) g.items.push_back(jnumber(static_cast<double>(id)));
            body.members.emplace_back("g", std::move(g));
            gone.clear();
        }
        os.out(player, json5::write(body));
    }
}

double object_rate(const scene::Object& o) {
    double rate = 0.0;
    for (const auto& c : o.components()) {
        const auto* lc = luau(c.get());
        if (lc && lc->klass->net_rate > 0.0) rate = rate > 0.0 ? std::min(rate, lc->klass->net_rate) : lc->klass->net_rate;
    }
    return rate;
}

} // namespace

void objects_end_tick(ModHost::Impl& impl, const double real_dt) {
    auto& os = os_of(impl);
    os.clock += std::max(0.0, real_dt);
    if (impl.side != Side::server || !os.out) {
        os.dirty.clear();
        os.gone.clear();
        return;
    }
    // NetRate: an object's changes go out at most so often (the latest values).
    std::vector<scene::ObjectId> changed;
    std::unordered_set<scene::ObjectId> held;
    for (const auto id : os.dirty) {
        auto* o = os.scene.find(id);
        if (!o) continue;
        auto& info = os.info[id];
        const double rate = object_rate(*o);
        if (rate > 0.0 && os.clock - info.published_at < 1.0 / rate) {
            held.insert(id);
            continue;
        }
        info.published_at = os.clock;
        changed.push_back(id);
    }
    os.dirty = std::move(held);
    // Parents before their children.
    const auto depth = [](const scene::Object* o) {
        int d = 0;
        for (; o->parent(); o = o->parent()) ++d;
        return d;
    };
    std::sort(changed.begin(), changed.end(), [&](const auto a, const auto b) {
        const int da = depth(os.scene.find(a)), db = depth(os.scene.find(b));
        return da != db ? da < db : a < b;
    });
    std::vector<PlayerData> players = impl.world_data ? impl.world_data->players() : std::vector<PlayerData>{};
    std::erase_if(players, [](const PlayerData& p) { return !p.connected; });
    std::set<std::uint64_t> here;
    for (const auto& player : players) {
        here.insert(player.id);
        auto& view = os.players[player.id];
        view.allowance = std::min(player_rate, view.allowance + player_rate * std::max(0.0, real_dt));
        std::vector<json5::Value> records;
        std::vector<scene::ObjectId> gone;
        bool behind = false;
        const auto consider = [&](const scene::Object& o) {
            const auto had = view.sent.find(o.id());
            const bool has = had != view.sent.end();
            if (!relevant(impl, os, o, player, has)) {
                if (has) {
                    gone.push_back(o.id());
                    view.sent.erase(had);
                }
                return;
            }
            const auto& info = os.info[o.id()];
            if (has && info.revision <= had->second) return;
            // Past his allowance: the rest at the next tick's scan (their
            // latest values then), so a mod's flood never fills the link.
            if (behind || view.allowance <= 0.0) {
                behind = true;
                return;
            }
            // A parent he lacks comes first (records go in the hierarchy's order).
            auto record = record_of(os, o, has ? had->second : 0);
            view.allowance -= static_cast<double>(json5::write(record).size());
            records.push_back(std::move(record));
            view.sent[o.id()] = info.revision;
        };
        if (os.clock - view.scanned >= rescan_s) {
            view.scanned = os.clock;
            for (auto* o : os.scene.ordered()) {
                if (!os.info[o->id()].dying) consider(*o);
            }
        } else {
            for (const auto id : changed) {
                auto* o = os.scene.find(id);
                if (o && !os.info[id].dying) consider(*o);
            }
        }
        for (const auto id : os.gone) {
            if (view.sent.erase(id)) gone.push_back(id);
        }
        if (behind) view.scanned = -1e18;
        send_player(os, player.id, records, gone);
    }
    std::erase_if(os.players, [&](const auto& p) { return !here.contains(p.first); });
    os.gone.clear();
}

namespace {

// A component the server sent, made here: the engine's, a class of the
// server's mod this player runs, else kept as it came (an unknown type).
std::unique_ptr<scene::Component> received_component(ModHost::Impl& impl, ObjectState& os, const std::string& type) {
    if (const auto* t = engine_type(os, type); t && t->name != "Transform") return os.registry.make(type);
    std::string ignored;
    if (type.find('/') != std::string::npos) {
        if (auto* c = resolve_class(impl, os, type, nullptr, ignored); c && finish_class(impl, os, *c, impl.main, ignored))
            return std::make_unique<LuauComponent>(*c);
    }
    return std::make_unique<scene::Unknown>(type);
}

void apply_received(ModHost::Impl& impl, ObjectState& os, const std::string& body) {
    const auto parsed = json5::parse(body);
    if (!parsed.ok() || !parsed.value->is_object()) {
        impl.write(LogLevel::warning, trf("mods: the server's objects not read: %s", parsed.error.c_str()));
        return;
    }
    const auto& tree = *parsed.value;
    std::vector<scene::ObjectId> waiting_parents;
    if (const auto* list = tree.find("o"); list && list->is_array()) {
        for (const auto& rec : list->items) {
            const auto* id_value = rec.find("i");
            if (!id_value || !id_value->is_number() || id_value->number < 1 || id_value->number > static_cast<double>(scene::max_object_id)) continue;
            const auto id = static_cast<scene::ObjectId>(id_value->number);
            auto* o = os.scene.find(id);
            if (o && os.info[id].view) {
                impl.write(LogLevel::warning, trf("mods: the server's object %llu has the id of one of ours: left out", static_cast<unsigned long long>(id)));
                continue;
            }
            if (!o) {
                o = &os.scene.create({}, nullptr, id);
                os.info[id].view = false;
                add_component(impl, os, *o, o->transform());
            }
            auto& info = os.info[id];
            info.dying = false;
            if (const auto* car = rec.find("car"); car && car->is_number() && car->number >= 1) info.car = static_cast<std::uint64_t>(car->number);
            if (const auto* n = rec.find("n"); n && n->is_string()) o->name = n->string;
            if (const auto* a = rec.find("a"); a && a->is_boolean()) o->active = a->boolean;
            if (const auto* t = rec.find("t"); t && t->is_array()) {
                info.tags.clear();
                for (const auto& tag : t->items) {
                    if (tag.is_string()) info.tags.push_back(tag.string);
                }
            }
            if (const auto* p = rec.find("p"); p && p->is_number()) {
                const auto parent_id = static_cast<scene::ObjectId>(p->number);
                auto* parent = parent_id ? os.scene.find(parent_id) : nullptr;
                info.pending_parent = 0;
                if (parent_id && !parent) {
                    info.pending_parent = parent_id;
                    waiting_parents.push_back(id);
                } else if (o->parent() != parent) {
                    os.scene.set_parent(*o, parent);
                }
            }
            if (const auto* c = rec.find("c"); c && c->is_array()) {
                for (const auto& entry : c->items) {
                    const auto* ri = entry.find("i");
                    if (!ri || !ri->is_number()) continue;
                    const auto remote = static_cast<std::uint64_t>(ri->number);
                    ComponentInfo* ci = nullptr;
                    if (const auto it = os.remote.find(remote); it != os.remote.end()) ci = component_info(os, it->second);
                    bool fresh = false;
                    if (!ci) {
                        const auto* t = entry.find("t");
                        if (!t || !t->is_string()) continue;
                        scene::Component* made = nullptr;
                        if (t->string == "Transform") {
                            made = &o->transform();
                        } else {
                            auto component = received_component(impl, os, t->string);
                            made = &o->add(std::move(component));
                        }
                        const auto local = component_of(os, *made) ? component_of(os, *made)->id : add_component(impl, os, *o, *made);
                        ci = component_info(os, local);
                        ci->remote = remote;
                        os.remote[remote] = local;
                        fresh = true;
                    }
                    if (const auto* e = entry.find("e"); e && e->is_boolean()) ci->enabled = e->boolean;
                    if (const auto* f = entry.find("f"); f && f->is_object()) {
                        auto* lc = luau(ci->component);
                        std::vector<reflect::Value> olds;
                        if (lc) olds = lc->values;
                        // The server's values of now: never an older version's to migrate.
                        reflect::Reading reading{.issues = {}, .unknown = &ci->component->unknown, .skip = {}, .live = true};
                        reflect::from_json5(ci->component->type(), ci->component->data(), *f, reading);
                        // What arrived: FieldChanged at a player too (§6.4), not for one just made.
                        if (lc && !fresh) {
                            for (std::size_t k = 0; k < lc->values.size(); ++k) {
                                if (lc->values[k] != olds[k])
                                    os.queued.push_back({.what = Queued::What::field, .component = ci->id, .object = id,
                                                         .name = pascal_case(lc->klass->type.members[k].name), .old = olds[k]});
                            }
                        }
                    }
                }
            }
            // A car's component (stage 5): the car knows it by its type.
            if (info.car) {
                for (const auto& c : o->components()) {
                    if (c.get() != &o->transform()) os.cars[info.car].objects[std::string(c->type_name())] = id;
                }
            }
            if (const auto* list_now = rec.find("l"); list_now && list_now->is_array()) {
                std::set<std::uint64_t> keep;
                for (const auto& item : list_now->items) {
                    if (item.is_number()) keep.insert(static_cast<std::uint64_t>(item.number));
                }
                for (const auto& c : o->components()) {
                    auto* ci = component_of(os, *c);
                    if (ci && ci->remote && !keep.contains(ci->remote) && c.get() != &o->transform()) ci->dying = true;
                }
            }
        }
    }
    for (const auto id : waiting_parents) {
        auto* o = os.scene.find(id);
        if (!o) continue;
        auto& info = os.info[id];
        if (auto* parent = os.scene.find(info.pending_parent)) {
            os.scene.set_parent(*o, parent);
            info.pending_parent = 0;
        }
    }
    if (const auto* gone = tree.find("g"); gone && gone->is_array()) {
        for (const auto& item : gone->items) {
            if (!item.is_number()) continue;
            const auto id = static_cast<scene::ObjectId>(item.number);
            if (auto* o = os.scene.find(id); o && !os.info[id].view) doom(os, *o);
        }
    }
}

// A method the host binds, an event: as their description has them.
reflect::Method described_method(const char* name, const reflect::Phase phase, const char* signature, const reflect::Side side = reflect::Side::both) {
    reflect::Method m;
    m.name = name;
    m.side = side;
    m.phase = phase;
    m.signature = signature;
    return m;
}

reflect::Event described_event(const char* name, const char* signature) {
    reflect::Event e;
    e.name = name;
    e.signature = signature;
    return e;
}

// The Transform as Luau sees it: Position a Vector, Rotation degrees, Scale.
reflect::TypeInfo transform_view() {
    reflect::TypeInfo t;
    t.name = "Transform";
    reflect::Member position;
    position.name = "position";
    position.meta.label = "position";
    position.meta.unit = "m";
    position.type = reflect::value_type<glm::dvec3>();
    position.address = [](const void* p) -> void* { return &static_cast<scene::Transform*>(const_cast<void*>(p))->position; };
    t.members.push_back(std::move(position));
    reflect::Member rotation;
    rotation.name = "rotation";
    rotation.meta.label = "rotation";
    rotation.meta.unit = "°";
    rotation.property = true;
    rotation.type = reflect::value_type<glm::vec3>();
    rotation.load = [](const void* p) -> std::shared_ptr<void> {
        const auto& q = static_cast<const scene::Transform*>(p)->rotation;
        return std::make_shared<glm::vec3>(glm::degrees(glm::eulerAngles(q)));
    };
    rotation.store = [](void* p, void* v) { static_cast<scene::Transform*>(p)->rotation = glm::quat(glm::radians(*static_cast<glm::vec3*>(v))); };
    t.members.push_back(std::move(rotation));
    reflect::Member scale;
    scale.name = "scale";
    scale.meta.label = "scale";
    scale.type = reflect::value_type<glm::vec3>();
    scale.address = [](const void* p) -> void* { return &static_cast<scene::Transform*>(const_cast<void*>(p))->scale; };
    t.members.push_back(std::move(scale));
    return t;
}

reflect::TypeInfo object_view() {
    reflect::TypeInfo t;
    t.name = "Object";
    reflect::Member name;
    name.name = "name";
    name.type = reflect::value_type<std::string>();
    name.address = [](const void* p) -> void* { return &static_cast<scene::Object*>(const_cast<void*>(p))->name; };
    t.members.push_back(std::move(name));
    reflect::Member active;
    active.name = "active";
    active.type = reflect::value_type<bool>();
    active.address = [](const void* p) -> void* { return &static_cast<scene::Object*>(const_cast<void*>(p))->active; };
    t.members.push_back(std::move(active));
    // Its methods, in the order of object_methods (bound in open_objects):
    // those that change it are commands on the server, done at once for a
    // player's own object.
    using reflect::Phase;
    t.methods = {
        described_method("children", Phase::read, "() -> { Object }"),
        described_method("get", Phase::read, "(typeName: string) -> Component?"),
        described_method("has", Phase::read, "(typeName: string) -> boolean"),
        described_method("add", Phase::command, "(typeName: string, fields: { [string]: any }?) -> Command<Component>"),
        described_method("remove", Phase::command, "(typeName: string) -> Command<nil>"),
        described_method("destroy", Phase::command, "() -> Command<nil>"),
        described_method("add_tag", Phase::command, "(tag: string) -> Command<nil>"),
        described_method("remove_tag", Phase::command, "(tag: string) -> Command<nil>"),
        described_method("has_tag", Phase::read, "(tag: string) -> boolean"),
        described_method("tags", Phase::read, "() -> { string }"),
    };
    t.events = {
        described_event("changed", "(componentType: string)"),
        described_event("destroying", "()"),
    };
    // Their commands are kept one for a thing and what of it they change
    // (the component's type, the tag, the object itself): the latest of a
    // mod stays, as a field's write; different types and tags are all done.
    for (auto& method : t.methods) {
        if (method.phase == Phase::command) method.policy = reflect::Policy::replace;
    }
    return t;
}

// What every component's handle has besides its type's fields.
reflect::TypeInfo component_view() {
    reflect::TypeInfo t;
    t.name = "Component";
    t.methods = {
        described_method("set", reflect::Phase::command, "(fields: { [string]: any }) -> Command<nil>"),
        described_method("emit", reflect::Phase::command, "(name: string, ...any) -> ()", reflect::Side::server),
    };
    t.methods[0].policy = reflect::Policy::replace; // a setter: the latest Set of a mod stays; Emit: every word, in order
    t.events = {described_event("field_changed", "(name: string, old: any)")};
    return t;
}

reflect::TypeInfo visual_view() {
    reflect::TypeInfo t;
    t.name = "Visual";
    const auto add = [&t](const char* name, reflect::ValueType type, std::function<void*(const void*)> address) {
        reflect::Member m;
        m.name = name;
        m.type = std::move(type);
        m.address = std::move(address);
        t.members.push_back(std::move(m));
    };
    add("offset", reflect::value_type<glm::vec3>(), [](const void* p) -> void* { return &static_cast<VisualData*>(const_cast<void*>(p))->offset; });
    add("rotation", reflect::value_type<glm::vec3>(), [](const void* p) -> void* { return &static_cast<VisualData*>(const_cast<void*>(p))->rotation; });
    add("scale", reflect::value_type<glm::vec3>(), [](const void* p) -> void* { return &static_cast<VisualData*>(const_cast<void*>(p))->scale; });
    add("visible", reflect::value_type<bool>(), [](const void* p) -> void* { return &static_cast<VisualData*>(const_cast<void*>(p))->visible; });
    t.methods = {described_method("node", reflect::Phase::read, "(name: string) -> VisualNode", reflect::Side::client)};
    return t;
}

} // namespace

void open_objects(ModHost::Impl& impl) {
    impl.objects = std::make_shared<ObjectState>();
    auto& os = *impl.objects;
    scene::register_scene_components(os.registry);
    os.registry.add<CarDataSet>();
    os.object_type = object_view();
    os.component_type = component_view();
    os.transform_type = transform_view();
    os.visual_type = visual_view();
    os.changed = os.object_type.find_event("changed");
    os.destroying = os.object_type.find_event("destroying");
    os.field_changed = os.component_type.find_event("field_changed");
    auto* i = &impl;
    auto* s = &os;
    // The described methods bound: called through their description (handles.cpp).
    for (int k = 0; k < static_cast<int>(std::size(object_methods)); ++k)
        impl.host->bind_method(os.object_type, object_methods[k], [i, k](lua_State* l, std::uint64_t) { return object_call(l, *i, k); });
    impl.host->bind_method(os.component_type, "set", [i](lua_State* l, const std::uint64_t id) { return component_method(l, *i, id, true); });
    impl.host->bind_method(os.component_type, "emit", [i](lua_State* l, const std::uint64_t id) { return component_method(l, *i, id, false); });
    impl.host->bind_method(os.visual_type, "node", [i](lua_State* l, const std::uint64_t id) { return visual_call(l, *i, 0, id, "Node"); });
    HandleKind object;
    object.name = "Object";
    object.find = [s](const std::uint64_t id) -> void* { return s->scene.find(id); };
    object.type = [s](std::uint64_t) { return &s->object_type; };
    object.own = [s](const std::uint64_t id) {
        const auto it = s->info.find(id);
        return it != s->info.end() && it->second.view;
    };
    object.changed = [s](const std::uint64_t id, const reflect::Member&, const reflect::Value&) { touch(*s, id, &ObjectInfo::meta); };
    object.get = [i](lua_State* l, const std::uint64_t id, const std::string_view key) { return object_get(l, *i, id, key); };
    object.described = &os.object_type;
    os.object_kind = impl.host->add_handle_kind(std::move(object));
    HandleKind component;
    component.name = "Component";
    component.find = [s](const std::uint64_t id) -> void* {
        const auto it = s->components.find(id);
        return it == s->components.end() ? nullptr : it->second.component->data();
    };
    component.type = [s](const std::uint64_t id) -> const reflect::TypeInfo* {
        const auto it = s->components.find(id);
        if (it == s->components.end()) return nullptr;
        const auto* o = s->scene.find(it->second.object);
        return o && it->second.component == &o->transform() ? &s->transform_type : &it->second.component->type();
    };
    component.own = [s](const std::uint64_t id) {
        const auto it = s->components.find(id);
        if (it == s->components.end()) return false;
        const auto info = s->info.find(it->second.object);
        return info != s->info.end() && info->second.view;
    };
    component.changed = [s, i](const std::uint64_t id, const reflect::Member& member, const reflect::Value& old) {
        auto* ci = component_info(*s, id);
        if (!ci) return;
        const auto rev = ++s->revision;
        ci->revision = rev;
        // The member of its type changed (the Transform is written through
        // its Luau view: found by its name; one not found: all of them).
        const auto& members = ci->component->type().members;
        ci->fields.resize(members.size(), ci->made);
        bool found = false;
        for (std::size_t k = 0; k < members.size(); ++k) {
            if (&members[k] != &member && members[k].name != member.name) continue;
            ci->fields[k] = rev;
            found = true;
        }
        if (!found) ci->fields.assign(members.size(), rev);
        if (luau(ci->component)) {
            s->queued.push_back({.what = Queued::What::field, .component = id, .object = ci->object, .name = pascal_case(member.name), .old = old});
        } else if (changed_heard(*i, *s, ci->object)) {
            s->queued.push_back({.what = Queued::What::changed, .object = ci->object, .name = std::string(ci->component->type_name())});
        }
        touch(*s, ci->object);
    };
    component.mine = [s](const std::uint64_t id, const std::string_view mod) {
        const auto it = s->components.find(id);
        if (it == s->components.end()) return false;
        const auto info = s->info.find(it->second.object);
        const auto* lc = luau(it->second.component);
        return info != s->info.end() && info->second.car && lc && lc->klass->mod_id == mod;
    };
    component.get = [i](lua_State* l, const std::uint64_t id, const std::string_view key) { return component_get(l, *i, id, key); };
    component.call = [i](lua_State* l, const std::uint64_t id, const std::string_view key) { return component_call(l, *i, id, key); };
    component.set = [i](lua_State* l, const std::uint64_t id, const std::string_view key) { return component_set(l, *i, id, key); };
    component.described = &os.component_type;
    os.component_kind = impl.host->add_handle_kind(std::move(component));
    HandleKind visual;
    visual.name = "Visual";
    visual.server_state = false;
    visual.find = [s, i](const std::uint64_t id) -> void* {
        if (i->side != Side::client || !s->scene.find(id)) return nullptr;
        return &s->info[id].visual;
    };
    visual.type = [s](std::uint64_t) { return &s->visual_type; };
    visual.described = &os.visual_type;
    os.visual_kind = impl.host->add_handle_kind(std::move(visual));
}

const reflect::TypeInfo* component_description(const ModHost::Impl& impl, const reflect::TypeInfo& type, const bool mod_class) {
    if (!impl.objects) return nullptr;
    return mod_class || impl.objects->registry.find(type.name) == &type ? &impl.objects->component_type : nullptr;
}

void add_object_members(lua_State* l, ModHost::Impl&, Mod& mod) {
    set_function(l, "Find", world_find);
    set_function(l, "FindByName", world_find_by_name);
    set_function(l, "WithTag", world_with_tag);
    set_function(l, "WithComponent", world_with_component);
    set_function(l, "InRadius", world_in_radius);
    set_function(l, "Create", world_create, &mod);
}

bool push_component_class(lua_State* l, ModHost::Impl& impl, Mod& mod, const std::string& name, std::string& error) {
    auto& os = os_of(impl);
    if (!class_name_ok(name)) {
        error = trf("component(\"%s\"): a class's name is a word of letters, digits and _ (Barrier, DoorLamp)", name.c_str());
        return false;
    }
    if (os.registry.find(name)) {
        error = trf("component(\"%s\"): the engine's component has that name; a mod's cannot take it", name.c_str());
        return false;
    }
    auto& classes = os.classes[mod.key];
    auto& c = classes[name];
    if (!c) {
        c = std::make_unique<ClassData>();
        c->name = mod.id() + "/" + name;
        c->short_name = name;
        c->mod_id = mod.id();
        c->mod = mod.key;
        lua_newtable(l);
        c->table = lua_ref(l, -1);
        return true;
    }
    lua_getref(l, c->table);
    return true;
}

int component_global(lua_State* l) {
    auto& impl = impl_of(l);
    Mod& mod = upvalue_mod(l);
    const std::string name = luaL_checkstring(l, 1);
    std::string error;
    if (!push_component_class(l, impl, mod, name, error)) raise(l, error);
    return 1;
}

bool finish_classes(ModHost::Impl& impl, Mod& mod, std::string& error) {
    auto& os = os_of(impl);
    const auto it = os.classes.find(mod.key);
    if (it == os.classes.end()) return true;
    ++os.classes_epoch; // a car's component that waited for a class (stage 5)
    for (auto& [_, c] : it->second) {
        if (!finish_class(impl, os, *c, mod.thread ? mod.thread : impl.main, error)) return false;
    }
    return true;
}

void objects_mod_gone(ModHost::Impl& impl, Mod& mod) {
    auto& os = os_of(impl);
    os.ticking_dirty = true;
    if (impl.side != Side::client || mod.retired) return;
    // A player's own objects of the mod go with it.
    std::vector<scene::ObjectId> mine;
    for (auto* o : os.scene.ordered()) {
        const auto& info = os.info[o->id()];
        if (info.view && info.mod == mod.id() && (!o->parent() || !os.info[o->parent()->id()].view || os.info[o->parent()->id()].mod != mod.id()))
            mine.push_back(o->id());
    }
    for (const auto id : mine) {
        if (auto* o = os.scene.find(id)) destroy_now(impl, os, *o);
    }
}

void objects_mod_switched(ModHost::Impl& impl, Mod& old, Mod& fresh) {
    auto& os = os_of(impl);
    os.ticking_dirty = true;
    ++os.classes_epoch;
    std::vector<std::uint64_t> ids;
    for (const auto& [id, ci] : os.components) {
        if (const auto* lc = luau(ci.component); lc && lc->klass->mod == old.key) ids.push_back(id);
    }
    std::sort(ids.begin(), ids.end());
    for (const auto id : ids) {
        auto* ci = component_info(os, id);
        auto* lc = luau(ci->component);
        auto* now = class_of(os, fresh, lc->klass->short_name);
        std::string error;
        if (!now || !finish_class(impl, os, *now, fresh.thread, error)) {
            if (!error.empty()) impl.note(fresh, LogLevel::warning, error);
            continue; // its fields kept; no code runs for it until its class comes back
        }
        // Its plain variables through the old version's Save.
        int saved = LUA_NOREF;
        bool had_save = false;
        if (ci->started && old.thread && push_method(old.thread, *lc->klass, "Save")) {
            lua_pop(old.thread, 1);
            had_save = true;
            if (call_method(impl, os, *ci, "Save", {}, 1)) {
                saved = lua_ref(old.thread, -1);
                lua_pop(old.thread, 1);
            }
        }
        if (now->version > lc->klass->version) {
            // A newer Version of the class: its fields as a file has them,
            // read as the new class reads an old file (its Migrate).
            const auto old_fields = reflect::to_json5(lc->klass->type, lc);
            lc->klass = now;
            lc->values = now->defaults;
            reflect::Reading reading{.issues = {}, .unknown = &lc->unknown, .skip = {}};
            reflect::from_json5(now->type, lc, old_fields, reading);
            for (const auto& issue : reading.issues) impl.note(fresh, LogLevel::warning, issue);
        } else {
            // The fields by name: those that still fit, the new defaults for the rest.
            std::vector<reflect::Value> values = now->defaults;
            for (std::size_t k = 0; k < now->type.members.size(); ++k) {
                if (const auto* was = lc->klass->type.find(now->type.members[k].name)) {
                    const auto index = static_cast<std::size_t>(was - lc->klass->type.members.data());
                    reflect::Value v = now->defaults[k];
                    if (now->type.members[k].type.set(&v, lc->values[index])) values[k] = v;
                }
            }
            lc->klass = now;
            lc->values = std::move(values);
        }
        ci->fields.assign(lc->values.size(), ++os.revision);
        ci->revision = os.revision;
        touch(os, ci->object, &ObjectInfo::structure);
        if (!ci->started) continue;
        if (had_save && fresh.thread && push_method(fresh.thread, *now, "Load")) {
            lua_pop(fresh.thread, 1);
            call_method(impl, os, *ci, "Load", [saved](lua_State* t) {
                lua_getref(t, saved);
                return 1;
            });
        } else {
            call_method(impl, os, *ci, "Start");
        }
        if (saved != LUA_NOREF) lua_unref(impl.main, saved);
    }
    for (auto& [_, c] : os.classes[fresh.key]) {
        if (c->finished) impl.host->add_type(c->type, c->name);
    }
}

bool class_description(const ModHost::Impl& impl, const reflect::TypeInfo& type, std::string& label, std::vector<std::string>& methods) {
    const auto& os = *impl.objects;
    for (const auto& [_, by_name] : os.classes) {
        for (const auto& [__, c] : by_name) {
            if (&c->type != &type) continue;
            label = c->label.empty() ? c->name : c->label;
            lua_State* l = impl.main;
            std::set<std::string> names;
            for (const ClassData* k = c.get(); k; k = k->base) {
                lua_getref(l, k->table);
                lua_pushnil(l);
                while (lua_next(l, -2) != 0) {
                    if (lua_isfunction(l, -1) && lua_type(l, -2) == LUA_TSTRING) names.insert(lua_tostring(l, -2));
                    lua_pop(l, 1);
                }
                lua_pop(l, 1);
            }
            methods.assign(names.begin(), names.end());
            return true;
        }
    }
    return false;
}

// --- ModHost -------------------------------------------------------------------------

void ModHost::set_objects_out(std::function<void(std::uint64_t, std::string)> send) {
    impl_->objects->out = std::move(send);
}

void ModHost::receive_objects(std::string body) {
    auto& os = *impl_->objects;
    if (os.received.size() >= 4096) {
        impl_->write(LogLevel::warning, tr("mods: the server's objects come faster than the frames take them: the oldest left"));
        os.received.pop_front();
    }
    os.received.push_back(std::move(body));
}

void ModHost::server_objects_gone() {
    impl_->objects->server_gone = true;
}

// --- the cars' components: the car's methods, Emitted, the status (stage 5) ---------------

std::uint64_t emitted_event(ModHost::Impl& impl, Mod& mod) {
    auto& e = impl.objects->emitted_events[mod.key];
    if (!e) e = impl.new_event("components.Emitted", EventSide::server);
    return e;
}

void car_components_status(const ModHost::Impl& impl, const Mod& mod, ModStatus& status) {
    const auto& os = *impl.objects;
    for (const auto& [_, car] : os.cars) {
        bool has = false;
        for (const auto& [type, __] : car.objects) {
            if (type.size() > mod.id().size() && type.compare(0, mod.id().size(), mod.id()) == 0 && type[mod.id().size()] == '/') {
                ++status.car_components;
                has = true;
            }
        }
        if (has) status.car_ticks_skipped += car.skipped;
    }
}

// The engine's own components of a car (stage 6, §6.5), read only: a
// table of how it is now (made anew each call, frozen); its names win over
// a mod's class of the same short name. -1: not one of the engine's.
int engine_component(lua_State* l, ModHost::Impl& impl, const std::uint64_t car, const std::string_view given, const bool has) {
    const auto name = folded(given);
    int which = -1;
    constexpr const char* names[] = {"doors", "lights", "pantographs", "cargo"};
    for (int k = 0; k < 4; ++k) {
        if (name == names[k]) which = k;
    }
    if (which < 0) return -1;
    const auto* c = slot_car(impl, car);
    const auto state = c && impl.world_data ? impl.world_data->car_engine_state(*c) : std::nullopt;
    const bool known = state && (which == 0 ? state->doors_known : which == 1 ? state->lights_known : which == 2 ? state->pantographs_known : state->cargo_known);
    if (has || !known) {
        if (has) lua_pushboolean(l, known);
        else lua_pushnil(l);
        return 1;
    }
    const auto& s = *state;
    const auto bits = [l](const std::uint8_t value, const int count) {
        lua_createtable(l, count, 0);
        for (int k = 0; k < count; ++k) {
            lua_pushboolean(l, (value >> k) & 1u);
            lua_rawseti(l, -2, k + 1);
        }
    };
    switch (which) {
    case 0:
        lua_createtable(l, 0, 5);
        lua_pushboolean(l, s.sides_open != 0);
        lua_setfield(l, -2, "Open");
        lua_pushboolean(l, (s.sides_open & 1u) != 0);
        lua_setfield(l, -2, "Right");
        lua_pushboolean(l, (s.sides_open & 2u) != 0);
        lua_setfield(l, -2, "Left");
        lua_pushnumber(l, s.sides_open);
        lua_setfield(l, -2, "GroupsOpen");
        lua_createtable(l, static_cast<int>(s.doors.size()), 0);
        for (std::size_t k = 0; k < s.doors.size(); ++k) {
            lua_createtable(l, 0, 3);
            lua_pushlstring(l, s.doors[k].name.data(), s.doors[k].name.size());
            lua_setfield(l, -2, "Name");
            lua_pushnumber(l, s.doors[k].group);
            lua_setfield(l, -2, "Group");
            lua_pushnumber(l, s.doors[k].open);
            lua_setfield(l, -2, "Open");
            lua_setreadonly(l, -1, true);
            lua_rawseti(l, -2, static_cast<int>(k + 1));
        }
        lua_setreadonly(l, -1, true);
        lua_setfield(l, -2, "Doors");
        break;
    case 1:
        lua_createtable(l, 0, 2);
        lua_createtable(l, static_cast<int>(s.lights.size()), 0);
        for (std::size_t k = 0; k < s.lights.size(); ++k) {
            lua_pushboolean(l, s.lights[k]);
            lua_rawseti(l, -2, static_cast<int>(k + 1));
        }
        lua_setreadonly(l, -1, true);
        lua_setfield(l, -2, "Lit");
        lua_pushnumber(l, static_cast<double>(std::count(s.lights.begin(), s.lights.end(), true)));
        lua_setfield(l, -2, "Shining");
        break;
    case 2:
        lua_createtable(l, 0, 2);
        bits(s.pantographs_wanted, 8);
        lua_setreadonly(l, -1, true);
        lua_setfield(l, -2, "Wanted");
        bits(s.pantographs_up, 8);
        lua_setreadonly(l, -1, true);
        lua_setfield(l, -2, "Up");
        break;
    default:
        lua_createtable(l, 0, 5);
        lua_pushboolean(l, s.loadable);
        lua_setfield(l, -2, "Loadable");
        lua_pushnumber(l, s.load_mass);
        lua_setfield(l, -2, "LoadMass");
        lua_pushnumber(l, s.mass_limit);
        lua_setfield(l, -2, "MassLimit");
        lua_pushnumber(l, s.fill_percent);
        lua_setfield(l, -2, "FillPercent");
        lua_createtable(l, static_cast<int>(s.loads.size()), 0);
        for (std::size_t k = 0; k < s.loads.size(); ++k) {
            lua_createtable(l, 0, 2);
            lua_pushlstring(l, s.loads[k].first.data(), s.loads[k].first.size());
            lua_setfield(l, -2, "Cargo");
            lua_pushnumber(l, s.loads[k].second);
            lua_setfield(l, -2, "Mass");
            lua_setreadonly(l, -1, true);
            lua_rawseti(l, -2, static_cast<int>(k + 1));
        }
        lua_setreadonly(l, -1, true);
        lua_setfield(l, -2, "Loads");
        break;
    }
    lua_setreadonly(l, -1, true);
    return 1;
}

int car_components_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t car, const std::string_view name) {
    constexpr const char* methods[] = {"Get", "Has", "Components", "AddComponent", "RemoveComponent", "ComponentLevel"};
    int method = -1;
    for (int k = 0; k < static_cast<int>(std::size(methods)); ++k) {
        if (name == methods[k]) method = k;
    }
    if (method < 0) return -1;
    auto& os = os_of(impl);
    const auto found = os.cars.find(car);
    CarInfo* info = found == os.cars.end() ? nullptr : &found->second;
    // The class a name at 2 is; nil: none (the engine's own, Doors and the rest, before: engine_component).
    const auto named = [&]() -> ClassData* {
        const std::string given = luaL_checkstring(l, 2);
        std::string error;
        auto* c = car_class(impl, os, given, error);
        if (!c && !error.empty()) raise(l, error);
        return c;
    };
    switch (method) {
    case 0:   // Get
    case 1: { // Has
        if (const int given = engine_component(l, impl, car, luaL_checkstring(l, 2), method == 1); given >= 0) return given;
        auto* c = named();
        auto* ci = c ? car_component(os, info, c->name) : nullptr;
        if (method == 1) lua_pushboolean(l, ci != nullptr);
        else if (ci) push_component(l, impl, ci->id);
        else lua_pushnil(l);
        return 1;
    }
    case 2: { // Components
        lua_createtable(l, info ? static_cast<int>(info->objects.size()) : 0, 0);
        int n = 0;
        if (info) {
            for (const auto& [type, _] : info->objects) {
                if (type == "CarDataSet") continue; // the engine's: car:GetData reads it
                if (auto* ci = car_component(os, info, type)) {
                    push_component(l, impl, ci->id);
                    lua_rawseti(l, -2, ++n);
                }
            }
        }
        return 1;
    }
    case 3:   // AddComponent(type, fields?)
    case 4: { // RemoveComponent(type)
        const char* what = method == 3 ? "car:AddComponent" : "car:RemoveComponent";
        if (impl.side == Side::client) raise(l, trf("%s: a car's components are the server's: ask the server through net", what));
        Mod* mod = impl.mod_of(l);
        if (!mod) raise(l, trf("%s: used outside a mod", what));
        const std::string given = luaL_checkstring(l, 2);
        if (engine_type(os, given)) raise(l, trf("%s: %s is the engine's: a car's own come from its file", what, given.c_str()));
        std::string error;
        auto* c = car_class(impl, os, given, error);
        if (!c && error.empty()) c = resolve_class(impl, os, given, mod, error); // a reload's new version made aside
        if (!c && method == 3) raise(l, error.empty() ? trf("%s: no component type %s", what, given.c_str()) : error);
        if (!c && !error.empty()) raise(l, error);
        const std::string type = c ? c->name : given;
        if (!(c && c->mod_id == mod->id()) && !mod->source.manifest.has(Permission::world))
            raise(l, trf("the mod has no permission '%s' (mod.json5)", to_string(Permission::world)));
        auto change = std::make_shared<Change>();
        change->car = car;
        change->text = type;
        if (method == 3) {
            if (!finish_class(impl, os, *c, l, error)) raise(l, error);
            auto made = std::make_unique<LuauComponent>(*c);
            fill_fields(l, impl, *made, 3);
            change->what = Change::What::car_add;
            change->made.push_back(std::move(made));
        } else {
            change->what = Change::What::car_remove;
        }
        ask(l, impl, *mod, false,
            Command{.phase = 1, .kind = method == 3 ? "car.add" : "car.remove", .target = "Car " + std::to_string(car) + " component " + type,
                    .label = trf("car %llu: its %s", static_cast<unsigned long long>(car), type.c_str())},
            change);
        return 1;
    }
    case 5: { // ComponentLevel: the server's
        auto* c = named();
        const auto at = c && info ? info->levels.find(c->name) : std::map<std::string, int>::const_iterator{};
        if (impl.side == Side::client || !c || !info || at == info->levels.end()) lua_pushnil(l);
        else lua_pushstring(l, level_name(at->second));
        return 1;
    }
    default: return -1;
    }
}

std::optional<Point> object_position(ModHost::Impl& impl, const HandleUserdata& handle) {
    auto& os = os_of(impl);
    if (handle.kind != os.object_kind) return std::nullopt;
    const auto* o = os.scene.find(handle.id);
    if (!o || os.info[o->id()].dying) return std::nullopt;
    const auto at = scene::world_pose(*o).position;
    return Point{at.x, at.y, at.z};
}

std::optional<std::uint64_t> object_of_handle(ModHost::Impl& impl, const HandleUserdata& handle, std::uint64_t* car) {
    auto& os = os_of(impl);
    std::uint64_t id = 0;
    if (handle.kind == os.object_kind) {
        id = handle.id;
    } else if (handle.kind == os.component_kind) {
        const auto* ci = component_info(os, handle.id);
        if (!ci || ci->dying) return std::nullopt;
        id = ci->object;
    } else {
        return std::nullopt;
    }
    const auto* o = os.scene.find(id);
    if (!o || os.info[id].dying) return std::nullopt;
    if (os.info[id].car) {
        if (car) *car = os.info[id].car;
        return std::nullopt;
    }
    return id;
}

std::optional<ObjectPose> object_pose(ModHost::Impl& impl, const std::uint64_t object) {
    auto& os = os_of(impl);
    const auto* o = os.scene.find(object);
    if (!o || os.info[object].dying) return std::nullopt;
    const auto pose = scene::world_pose(*o);
    return ObjectPose{.position = {pose.position.x, pose.position.y, pose.position.z},
                      .rotation = {pose.rotation.x, pose.rotation.y, pose.rotation.z, pose.rotation.w}};
}

std::vector<std::pair<std::uint64_t, Point>> drawn_object_places(ModHost::Impl& impl) {
    std::vector<std::pair<std::uint64_t, Point>> out;
    for (const auto& d : impl.host->drawn_objects()) out.emplace_back(d.id, d.position);
    return out;
}

void push_world_object(lua_State* l, ModHost::Impl& impl, const std::uint64_t object) {
    auto& os = os_of(impl);
    if (!os.scene.find(object) || os.info[object].dying) {
        lua_pushnil(l);
        return;
    }
    impl.host->push_handle(l, os.object_kind, object);
}

std::optional<core::json5::Value> car_data_set(ModHost::Impl& impl, const std::uint64_t car, const std::string_view path) {
    if (!impl.objects) return std::nullopt;
    auto& os = *impl.objects;
    const auto found = os.cars.find(car);
    auto* ci = found == os.cars.end() ? nullptr : car_component(os, &found->second, "CarDataSet");
    auto* set = ci ? dynamic_cast<CarDataSet*>(ci->component) : nullptr;
    if (!set) return std::nullopt;
    if (set->parsed_of != set->fields) {
        auto read = core::json5::parse(set->fields);
        set->parsed = read.value ? std::move(*read.value) : core::json5::Value{};
        set->parsed_of = set->fields;
    }
    if (!set->parsed.is_object()) return std::nullopt;
    for (const auto& [name, value] : set->parsed.members) {
        if (name == path) return value;
    }
    return std::nullopt;
}

std::vector<ModHost::CarDataSetInfo> ModHost::car_data_sets() const {
    std::vector<CarDataSetInfo> out;
    if (!impl_->objects) return out;
    auto& os = *impl_->objects;
    for (auto& [car, info] : os.cars) {
        auto* ci = car_component(os, &info, "CarDataSet");
        const auto* set = ci ? dynamic_cast<const CarDataSet*>(ci->component) : nullptr;
        if (set && set->fields != "{}") out.push_back({.car = car, .fields = set->fields, .by = set->by});
    }
    std::sort(out.begin(), out.end(), [](const CarDataSetInfo& a, const CarDataSetInfo& b) { return a.car < b.car; });
    return out;
}

void ModHost::car_data_changed(const std::uint64_t car, const std::string& fields, const std::string& by) {
    auto& impl = *impl_;
    if (!impl.objects || impl.side == Side::client) return;
    auto& os = *impl.objects;
    const auto found = os.cars.find(car);
    auto* ci = found == os.cars.end() ? nullptr : car_component(os, &found->second, "CarDataSet");
    if (!ci) {
        if (fields == "{}") return; // nothing was set and nothing is
        // The car's first: its own levels are asked at the cars' next look.
        auto& info = os.cars[car];
        info.seen = true;
        auto made = std::make_unique<CarDataSet>();
        made->fields = fields;
        made->by = by;
        make_car_object(impl, os, car, info, std::move(made));
        return;
    }
    auto* set = dynamic_cast<CarDataSet*>(ci->component);
    if (!set || (set->fields == fields && set->by == by)) return;
    set->fields = fields;
    set->by = by;
    const auto rev = ++os.revision;
    ci->revision = rev;
    ci->fields.assign(ci->component->type().members.size(), rev);
    touch(os, ci->object);
}

std::string ModHost::server_objects_state() const {
    auto& os = *impl_->objects;
    auto list = jarray();
    for (auto* o : os.scene.ordered()) {
        const auto& info = os.info[o->id()];
        if (info.view || info.dying) continue;
        auto rec = jobject();
        rec.members.emplace_back("i", jnumber(static_cast<double>(o->id())));
        rec.members.emplace_back("w", jbool(true));
        if (info.car) rec.members.emplace_back("car", jnumber(static_cast<double>(info.car)));
        rec.members.emplace_back("n", jtext(o->name));
        rec.members.emplace_back("a", jbool(o->active));
        rec.members.emplace_back("p", jnumber(o->parent() ? static_cast<double>(o->parent()->id()) : 0.0));
        auto tags = jarray();
        for (const auto& t : info.tags) tags.items.push_back(jtext(t));
        rec.members.emplace_back("t", std::move(tags));
        auto ids = jarray();
        auto entries = jarray();
        for (const auto& c : o->components()) {
            const auto* ci = component_of(os, *c);
            if (!ci || !ci->remote || ci->dying) continue;
            ids.items.push_back(jnumber(static_cast<double>(ci->remote)));
            auto entry = jobject();
            entry.members.emplace_back("i", jnumber(static_cast<double>(ci->remote)));
            entry.members.emplace_back("t", jtext(c->type_name()));
            entry.members.emplace_back("e", jbool(ci->enabled));
            auto f = reflect::to_json5(c->type(), c->data());
            for (const auto& kept : c->unknown) f.members.push_back(kept);
            entry.members.emplace_back("f", std::move(f));
            entries.items.push_back(std::move(entry));
        }
        rec.members.emplace_back("l", std::move(ids));
        rec.members.emplace_back("c", std::move(entries));
        list.items.push_back(std::move(rec));
    }
    if (list.items.empty()) return {};
    auto body = jobject();
    body.members.emplace_back("o", std::move(list));
    return json5::write(body);
}

std::vector<DrawnObject> ModHost::drawn_objects() const {
    auto& os = *impl_->objects;
    std::vector<DrawnObject> out;
    auto posed = object_nodes(*impl_);
    const auto coloured = object_materials(*impl_);
    const auto animated = object_animations(*impl_);
    for (auto* o : os.scene.ordered()) {
        const auto& info = os.info[o->id()];
        if (info.dying || !info.visual.visible || !o->active_in_hierarchy()) continue;
        const auto* model = o->get<scene::Model>();
        if (!model || model->file.path.empty()) continue;
        if (const auto* ci = component_of(os, *model); ci && (!ci->enabled || ci->dying)) continue;
        // A mod's own model: "@<mod id>/<path>", read from that mod's files here.
        std::shared_ptr<const core::Vfs> files;
        if (model->file.path.front() == '@') {
            const auto slash = model->file.path.find('/');
            const auto id = model->file.path.substr(1, slash == std::string::npos ? 0 : slash - 1);
            for (const auto& mod : impl_->mods) {
                if (!mod->retired && mod->id() == id) files = mod->source.files;
            }
            if (!files) continue;
        }
        const auto pose = scene::world_pose(*o);
        const auto& v = info.visual;
        const glm::dvec3 offset = glm::dvec3(pose.rotation * (v.offset * pose.scale));
        const glm::quat rotation = pose.rotation * glm::quat(glm::radians(v.rotation));
        const glm::vec3 scale = pose.scale * v.scale;
        out.push_back({.id = o->id(),
                       .model = model->file.path,
                       .files = std::move(files),
                       .position = {pose.position.x + offset.x, pose.position.y + offset.y, pose.position.z + offset.z},
                       .rotation = {rotation.x, rotation.y, rotation.z, rotation.w},
                       .scale = {scale.x, scale.y, scale.z}});
        if (const auto it = posed.find(o->id()); it != posed.end()) out.back().nodes = std::move(it->second);
        if (const auto it = coloured.find(o->id()); it != coloured.end()) {
            out.back().tint = it->second.first;
            out.back().emission = it->second.second;
        }
        if (const auto it = animated.find(o->id()); it != animated.end()) out.back().animation = it->second;
    }
    return out;
}

std::size_t ModHost::object_count() const noexcept {
    return impl_->objects->scene.size();
}

// --- the editor's catalog -----------------------------------------------------------

struct ComponentCatalog::Impl {
    std::vector<std::string> problems; // before the host: its unloading still writes here
    std::unique_ptr<ModHost> host;
};

ComponentCatalog::ComponentCatalog(std::vector<ModSource> mods) : impl_(std::make_unique<Impl>()) {
    auto& c = *impl_;
    c.host = std::make_unique<ModHost>(Side::server);
    auto& i = *c.host->impl_;
    i.catalog_only = true;
    // Neither side: SERVER and CLIENT false (the editor runs no world).
    lua_State* l = i.main;
    lua_pushvalue(l, LUA_GLOBALSINDEX);
    lua_setreadonly(l, -1, false);
    lua_pushboolean(l, 0);
    lua_setfield(l, -2, "SERVER");
    lua_pushboolean(l, 0);
    lua_setfield(l, -2, "CLIENT");
    lua_setreadonly(l, -1, true);
    lua_pop(l, 1);
    auto* problems = &c.problems;
    c.host->set_log([problems](const LogLevel level, const std::string& line) {
        if (level == LogLevel::error) problems->push_back(line);
    });
    c.host->load(std::move(mods), Snapshot{});
}

ComponentCatalog::~ComponentCatalog() = default;

namespace {

std::vector<const ClassData*> catalog_classes(const ModHost::Impl& i) {
    std::vector<const ClassData*> out;
    for (const auto& m : i.mods) {
        const auto it = i.objects->classes.find(m->key);
        if (it == i.objects->classes.end()) continue;
        for (const auto& [_, c] : it->second) {
            if (c->finished) out.push_back(c.get());
        }
    }
    std::sort(out.begin(), out.end(), [](const auto* a, const auto* b) { return a->name < b->name; });
    return out;
}

} // namespace

std::vector<const reflect::TypeInfo*> ComponentCatalog::types() const {
    std::vector<const reflect::TypeInfo*> out;
    for (const auto* c : catalog_classes(*impl_->host->impl_)) out.push_back(&c->type);
    return out;
}

std::string ComponentCatalog::label(const reflect::TypeInfo& type) const {
    for (const auto* c : catalog_classes(*impl_->host->impl_)) {
        if (&c->type == &type) return c->label;
    }
    return {};
}

void ComponentCatalog::register_types(scene::Registry& registry) const {
    for (const auto* c : catalog_classes(*impl_->host->impl_)) {
        registry.add(c->type, [c]() -> std::unique_ptr<scene::Component> { return std::make_unique<LuauComponent>(*c); });
    }
}

const std::vector<std::string>& ComponentCatalog::problems() const noexcept {
    return impl_->problems;
}

} // namespace openrts::mods
