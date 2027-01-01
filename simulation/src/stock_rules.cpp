// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/stock_rules.hpp>

#include <openrts/script/luau.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

#include <lua.h>

namespace openrts::simulation {

struct StockRules::Impl {
    struct Script {
        std::string name;
        std::unique_ptr<script::Vm> vm;
        bool broken = false;
    };
    std::vector<Script> scripts;
    std::string messages;
    std::mutex lock; // load_wagon may run on loading threads
};

StockRules::StockRules() : impl_(std::make_unique<Impl>()) {}
StockRules::~StockRules() = default;

std::shared_ptr<StockRules> StockRules::load(const core::Vfs& vfs, std::string& messages) {
    std::shared_ptr<StockRules> rules(new StockRules());
    rules->self_ = rules;
    const auto folder = core::VirtualPath::parse("TRAINS/OPENRTS/STOCK");
    if (!folder || !vfs.is_directory(*folder)) return rules;
    auto entries = vfs.list(*folder);
    std::sort(entries.begin(), entries.end(), [](const core::VfsEntry& a, const core::VfsEntry& b) { return a.path.key() < b.path.key(); });
    for (const auto& entry : entries) {
        const auto name = std::string(entry.path.filename());
        if (entry.directory || !core::fold_case(name).ends_with(".luau")) continue;
        std::string error;
        const auto source = vfs.read(entry.path, &error);
        if (!source) {
            messages += "stock rules: " + name + ": " + error + "\n";
            continue;
        }
        const auto chunk = script::compile(*source, name, error);
        if (!chunk) {
            messages += "stock rules: " + error + "\n";
            continue;
        }
        auto vm = std::make_unique<script::Vm>(script::Kind::stock_rules);
        if (!vm->run(*chunk, error)) {
            messages += "stock rules: " + error + "\n";
            continue;
        }
        lua_State* t = vm->thread();
        lua_getglobal(t, "car");
        const bool has_car = lua_isfunction(t, -1);
        lua_pop(t, 1);
        if (!has_car) {
            messages += "stock rules: " + name + ": no function car(c)\n";
            continue;
        }
        rules->impl_->scripts.push_back({name, std::move(vm), false});
    }
    return rules;
}

std::size_t StockRules::scripts() const noexcept { return impl_->scripts.size(); }

std::string StockRules::take_messages() {
    const std::scoped_lock guard(impl_->lock);
    return std::exchange(impl_->messages, {});
}

namespace {

const char* type_name(const formats::WagonKind kind) {
    switch (kind) {
    case formats::WagonKind::engine: return "engine";
    case formats::WagonKind::passenger: return "passenger";
    case formats::WagonKind::freight: return "freight";
    case formats::WagonKind::tender: return "tender";
    default: return "other";
    }
}

const char* engine_type_name(const formats::EngineKind kind) {
    switch (kind) {
    case formats::EngineKind::electric: return "electric";
    case formats::EngineKind::diesel: return "diesel";
    case formats::EngineKind::steam: return "steam";
    default: return nullptr;
    }
}

} // namespace

namespace {

// A field's value as a car's file writes it: a number, text, true/false, "x y z".
std::optional<std::string> field_text(lua_State* t, const int index) {
    switch (lua_type(t, index)) {
    case LUA_TBOOLEAN: return std::string(lua_toboolean(t, index) ? "true" : "false");
    case LUA_TNUMBER: {
        char buffer[32];
        std::snprintf(buffer, sizeof buffer, "%.17g", lua_tonumber(t, index));
        return std::string(buffer);
    }
    case LUA_TSTRING: return std::string(lua_tostring(t, index));
    case LUA_TVECTOR: {
        const float* v = lua_tovector(t, index);
        char buffer[96];
        std::snprintf(buffer, sizeof buffer, "%.9g %.9g %.9g", v[0], v[1], v[2]);
        return std::string(buffer);
    }
    default: return std::nullopt;
    }
}

// c.components as the scripts leave it (docs/mods-api.md §6.4): "type", or
// { Type = "type", Field = value, ... }, or { Type = "type", Remove = true }.
std::vector<formats::CarComponentEntry> read_components(lua_State* t, const int car, std::string& problem) {
    std::vector<formats::CarComponentEntry> out;
    lua_getfield(t, car, "components");
    if (lua_istable(t, -1)) {
        const int list = lua_gettop(t);
        const int n = lua_objlen(t, list);
        for (int i = 1; i <= n; ++i) {
            lua_rawgeti(t, list, i);
            formats::CarComponentEntry e;
            if (lua_type(t, -1) == LUA_TSTRING) {
                e.type = lua_tostring(t, -1);
            } else if (lua_istable(t, -1)) {
                const int entry = lua_gettop(t);
                lua_pushnil(t);
                while (lua_next(t, entry) != 0) {
                    if (lua_type(t, -2) == LUA_TSTRING) {
                        const std::string key = lua_tostring(t, -2);
                        if (key == "Type") {
                            if (lua_type(t, -1) == LUA_TSTRING) e.type = lua_tostring(t, -1);
                        } else if (key == "Remove") {
                            if (lua_toboolean(t, -1)) e.act = formats::CarComponentEntry::Act::remove;
                        } else if (const auto value = field_text(t, -1)) {
                            e.fields.emplace_back(key, *value);
                        }
                    }
                    lua_pop(t, 1);
                }
            }
            lua_pop(t, 1);
            if (e.type.empty()) {
                problem = "components: entry " + std::to_string(i) + " is neither a type's name nor { Type = \"mod/Name\", ... }";
                continue;
            }
            out.push_back(std::move(e));
        }
    }
    lua_pop(t, 1);
    return out;
}

void push_components(lua_State* t, const std::vector<formats::CarComponentEntry>& list) {
    lua_createtable(t, static_cast<int>(list.size()), 0);
    int n = 0;
    for (const auto& e : list) {
        if (e.act == formats::CarComponentEntry::Act::add && e.fields.empty()) {
            lua_pushlstring(t, e.type.data(), e.type.size());
        } else {
            lua_createtable(t, 0, static_cast<int>(e.fields.size()) + 2);
            lua_pushlstring(t, e.type.data(), e.type.size());
            lua_setfield(t, -2, "Type");
            if (e.act == formats::CarComponentEntry::Act::remove) {
                lua_pushboolean(t, 1);
                lua_setfield(t, -2, "Remove");
            }
            for (const auto& [name, value] : e.fields) {
                lua_pushlstring(t, value.data(), value.size());
                lua_setfield(t, -2, name.c_str());
            }
        }
        lua_rawseti(t, -2, ++n);
    }
}

} // namespace

formats::WagonOverrides StockRules::apply(const formats::WagonDefinition& car, const std::string_view folder, const std::string_view file,
                                          const bool engine) {
    formats::WagonOverrides out;
    const std::scoped_lock guard(impl_->lock);
    if (impl_->scripts.empty()) return out;
    // What the car says so far, and what each script makes of it.
    std::string distributor = formats::brake_distributor_name(car.brakes.distributor);
    float on = car.engine ? car.engine->compressor_restart : 0.0f;
    float off = car.engine ? car.engine->main_reservoir_max : 0.0f;
    float capacity = car.engine ? car.engine->compressor_capacity : 0.0f;
    auto gear = car.draft_gear;
    bool passenger = car.passenger_train;
    const bool ep = (car.brakes.equipment & 4) || (car.brakes.system & 2);
    for (auto& s : impl_->scripts) {
        if (s.broken) continue;
        lua_State* t = s.vm->thread();
        lua_getglobal(t, "car");
        lua_createtable(t, 0, 12);
        const auto text = [t](const char* key, const std::string_view value) {
            lua_pushlstring(t, value.data(), value.size());
            lua_setfield(t, -2, key);
        };
        const auto number = [t](const char* key, const double value) {
            lua_pushnumber(t, value);
            lua_setfield(t, -2, key);
        };
        const auto flag = [t](const char* key, const bool value) {
            lua_pushboolean(t, value ? 1 : 0);
            lua_setfield(t, -2, key);
        };
        text("folder", folder);
        text("file", file);
        text("name", car.display_name.empty() ? car.name : car.display_name);
        flag("engine", engine);
        text("type", type_name(car.kind));
        if (car.engine) {
            if (const char* kind = engine_type_name(car.engine->kind)) text("engine_type", kind);
        }
        flag("ep", ep);
        number("mass", car.mass / 1000.0);
        if (!distributor.empty()) text("distributor", distributor);
        if (on > 0.0f) number("compressor_on", on);
        if (off > 0.0f) number("compressor_off", off);
        if (capacity > 0.0f) number("compressor_capacity", capacity);
        if (gear != formats::DraftGear::file) text("draft_gear", formats::draft_gear_name(gear));
        flag("passenger", passenger);
        // The mods' components the rules before gave (level 1, docs/mods-api.md §6.4).
        push_components(t, out.components);
        lua_setfield(t, -2, "components");
        lua_pushvalue(t, -1);
        const int table = lua_ref(t, -1);
        lua_pop(t, 1);
        std::string error;
        if (!s.vm->call(1, 0, error)) {
            lua_unref(t, table);
            impl_->messages += "stock rules: " + error + " (the script is left out)\n";
            s.broken = true;
            continue;
        }
        // Back: what it set.
        lua_getref(t, table);
        lua_unref(t, table);
        lua_getfield(t, -1, "distributor");
        if (lua_isstring(t, -1)) {
            const std::string value = lua_tostring(t, -1);
            if (formats::brake_distributor_from(value)) {
                distributor = formats::brake_distributor_name(*formats::brake_distributor_from(value));
                out.distributor = formats::brake_distributor_from(value);
            } else if (impl_->messages.find(value) == std::string::npos) {
                impl_->messages += "stock rules: " + s.name + ": distributor \"" + value + "\" is not 483, 292, 305-000 or 305-001\n";
            }
        }
        lua_pop(t, 1);
        const auto read = [&](const char* key, float& value, std::optional<float>& given) {
            lua_getfield(t, -1, key);
            if (lua_isnumber(t, -1)) {
                const double v = lua_tonumber(t, -1);
                if (std::isfinite(v) && v > 0.0 && v < 20.0 && static_cast<float>(v) != value) {
                    value = static_cast<float>(v);
                    given = value;
                }
            }
            lua_pop(t, 1);
        };
        read("compressor_on", on, out.compressor_on);
        read("compressor_off", off, out.compressor_off);
        read("compressor_capacity", capacity, out.compressor_capacity);
        // The draft gear: a name, or nil / "none" for the file's coupling.
        lua_getfield(t, -1, "draft_gear");
        if (lua_isstring(t, -1)) {
            const std::string value = lua_tostring(t, -1);
            if (const auto named = formats::draft_gear_from(value)) {
                gear = *named;
            } else if (impl_->messages.find(value) == std::string::npos) {
                impl_->messages += "stock rules: " + s.name + ": draft_gear \"" + value + "\" is not Ш-1-ТМ, Р-2П, Р-5П, passenger or none\n";
            }
        } else if (lua_isnil(t, -1)) {
            gear = formats::DraftGear::file;
        }
        lua_pop(t, 1);
        // A passenger train's car: true or false (nil: false).
        lua_getfield(t, -1, "passenger");
        passenger = lua_toboolean(t, -1) != 0;
        lua_pop(t, 1);
        std::string problem;
        out.components = read_components(t, lua_gettop(t), problem);
        if (!problem.empty() && impl_->messages.find(s.name + ": " + problem) == std::string::npos)
            impl_->messages += "stock rules: " + s.name + ": " + problem + "\n";
        lua_pop(t, 1);
    }
    // What the last script left (one may take back what one before gave).
    if (gear != car.draft_gear) out.draft_gear = gear;
    if (passenger != car.passenger_train) out.passenger_train = passenger;
    return out;
}

formats::WagonRules StockRules::of(const core::Vfs& vfs) {
    static std::mutex lock;
    static std::map<const core::Vfs*, std::shared_ptr<StockRules>> cache;
    const std::scoped_lock guard(lock);
    auto& rules = cache[&vfs];
    if (!rules) {
        std::string messages;
        rules = load(vfs, messages);
        if (!messages.empty()) std::fprintf(stderr, "%s", messages.c_str());
    }
    return rules->hook();
}

formats::WagonRules StockRules::hook() {
    auto self = self_.lock();
    if (!self || self->scripts() == 0) return {};
    return [self](const formats::WagonDefinition& car, const std::string_view folder, const std::string_view file, const bool engine) {
        return self->apply(car, folder, file, engine);
    };
}

} // namespace openrts::simulation
