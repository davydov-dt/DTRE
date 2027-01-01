// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/scene/prefab.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <set>

#include <openrts/core/hash.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene_file.hpp>

namespace openrts::scene {

namespace json5 = core::json5;

void describe(reflect::Type<Prefab>& type) {
    type.name("Prefab");
    type.field("prefab", &Prefab::file, {.label = "Prefab file", .asset = "prefab"});
}

void describe(reflect::Type<PrefabPart>& type) {
    type.name("PrefabPart");
}

namespace {

json5::Value string(const std::string_view text) {
    json5::Value out;
    out.kind = json5::Kind::string;
    out.string = text;
    return out;
}

json5::Value boolean(const bool value) {
    json5::Value out;
    out.kind = json5::Kind::boolean;
    out.boolean = value;
    return out;
}

json5::Value id_value(const ObjectId id) {
    json5::Value out;
    out.kind = json5::Kind::number;
    out.number = static_cast<double>(id);
    return out;
}

bool read_id(const json5::Value& value, ObjectId& out) {
    if (!value.is_number() || !(value.number >= 1.0 && value.number <= static_cast<double>(max_object_id)) || value.number != std::floor(value.number))
        return false;
    out = static_cast<ObjectId>(value.number);
    return true;
}

// One problem of a prefab once, however many copies meet it.
void add_problem(std::vector<PrefabProblem>& problems, const PrefabProblem& problem) {
    const bool had = std::any_of(problems.begin(), problems.end(), [&](const PrefabProblem& p) {
        return p.kind == problem.kind && p.prefab == problem.prefab && p.detail == problem.detail;
    });
    if (!had) problems.push_back(problem);
}

json5::Value* member(json5::Value& object, const std::string_view name) {
    for (auto& [key, value] : object.members)
        if (key == name) return &value;
    return nullptr;
}

std::string_view component_type(const json5::Value& item) {
    const auto* type = item.is_object() ? item.find("type") : nullptr;
    return type && type->is_string() ? std::string_view(type->string) : std::string_view();
}

// A state's component of this type; null: none, or more than one (types
// not known may be there twice: which is which is not told).
const json5::Value* component_of(const json5::Value& state, const std::string_view type) {
    const auto* components = state.find("components");
    if (!components || !components->is_array()) return nullptr;
    const json5::Value* found = nullptr;
    for (const auto& item : components->items) {
        if (component_type(item) != type) continue;
        if (found) return nullptr;
        found = &item;
    }
    return found;
}

std::size_t count_of(const json5::Value& state, const std::string_view type) {
    const auto* components = state.find("components");
    if (!components || !components->is_array()) return 0;
    return static_cast<std::size_t>(
        std::count_if(components->items.begin(), components->items.end(), [&](const json5::Value& item) { return component_type(item) == type; }));
}

// An object without what is its own in its scene: its id and place, its
// link to a tile's UiD, what a copy in it has otherwise (its parts have it).
json5::Value part_state(const Object& object) {
    auto state = object_to_json5(object);
    std::erase_if(state.members, [](const auto& m) { return m.first == "id" || m.first == "parent" || m.first == "index"; });
    if (auto* components = member(state, "components")) {
        std::erase_if(components->items, [](const json5::Value& item) {
            const auto type = component_type(item);
            return type == "MstsLink" || type == "PrefabPart";
        });
        for (auto& item : components->items)
            if (component_type(item) == "Prefab") std::erase_if(item.members, [](const auto& m) { return m.first == "overrides"; });
    }
    return state;
}

std::uint64_t hash_of(const json5::Value& state) {
    // 0 is "make it again" (PrefabPart::made).
    const auto hash = core::hash64(json5::write(state));
    return hash ? hash : 1;
}

// The same id at every reading: of the copy's and the object's.
ObjectId part_id(const ObjectId copy, const std::vector<ObjectId>& object) {
    std::string bytes(sizeof(ObjectId) * (object.size() + 1), '\0');
    std::memcpy(bytes.data(), &copy, sizeof(copy));
    std::memcpy(bytes.data() + sizeof(copy), object.data(), sizeof(ObjectId) * object.size());
    const auto id = core::hash64(bytes) & max_object_id;
    return id ? id : 1;
}

// (A float written and read again is the same: 0.8 for 0.800000012.)
bool same(const json5::Value& a, const json5::Value& b) {
    if (a.kind != b.kind) return false;
    switch (a.kind) {
    case json5::Kind::null: return true;
    case json5::Kind::boolean: return a.boolean == b.boolean;
    case json5::Kind::number:
        return a.number == b.number || (std::isnan(a.number) && std::isnan(b.number))
               || ((a.single || b.single) && static_cast<float>(a.number) == static_cast<float>(b.number));
    case json5::Kind::string: return a.string == b.string;
    case json5::Kind::array:
        return a.items.size() == b.items.size() && std::equal(a.items.begin(), a.items.end(), b.items.begin(), same);
    case json5::Kind::object:
        return a.members.size() == b.members.size() && std::all_of(a.members.begin(), a.members.end(), [&](const auto& m) {
                   const auto* other = b.find(m.first);
                   return other && same(m.second, *other);
               });
    }
    return false;
}

// The same, a place's last bits aside: a part moved back, or turned about
// itself, comes out of its parents' poses a few bits off.
bool same_field(const std::string_view type, const std::string_view field, const json5::Value& a, const json5::Value& b) {
    if (same(a, b)) return true;
    if (type != "Transform" || !a.is_array() || !b.is_array() || a.items.size() != b.items.size()) return false;
    const auto near_all = [&](const double sign, const double limit, const bool relative) {
        for (std::size_t i = 0; i < a.items.size(); ++i) {
            if (!a.items[i].is_number() || !b.items[i].is_number()) return false;
            const double x = a.items[i].number, y = b.items[i].number * sign;
            if (!(std::abs(x - y) <= limit * (relative ? (std::max)(1.0, std::abs(x)) : 1.0))) return false;
        }
        return true;
    };
    if (field == "position") return near_all(1.0, 1e-6, false);
    if (field == "rotation") return near_all(1.0, 2e-6, false) || near_all(-1.0, 2e-6, false);
    if (field == "scale") return near_all(1.0, 2e-6, true);
    return false;
}

PrefabOverride read_override(const json5::Value& item) {
    PrefabOverride out;
    const auto keep = [&] {
        PrefabOverride whole;
        whole.value = item;
        whole.kept = true;
        return whole;
    };
    if (!item.is_object()) return keep();
    bool valued = false;
    for (const auto& [name, value] : item.members) {
        if (name == "object") {
            ObjectId id = 0;
            if (read_id(value, id)) {
                out.object = {id};
            } else if (value.is_array()) {
                for (const auto& one : value.items) {
                    if (!read_id(one, id)) return keep();
                    out.object.push_back(id);
                }
            }
        } else if (name == "component" && value.is_string()) {
            out.component = value.string;
        } else if (name == "field" && value.is_string()) {
            out.field = value.string;
        } else if (name == "value") {
            out.value = value;
            valued = true;
        } else {
            return keep();
        }
    }
    if (out.object.empty() || !valued || (out.component.empty() && out.field != "name" && out.field != "active")) return keep();
    return out;
}

json5::Value override_item(const PrefabOverride& change) {
    if (change.kept) return change.value;
    json5::Value out;
    out.kind = json5::Kind::object;
    if (change.object.size() == 1) {
        out.members.emplace_back("object", id_value(change.object.front()));
    } else {
        json5::Value path;
        path.kind = json5::Kind::array;
        for (const auto id : change.object) path.items.push_back(id_value(id));
        out.members.emplace_back("object", std::move(path));
    }
    if (!change.component.empty()) out.members.emplace_back("component", string(change.component));
    if (!change.field.empty()) out.members.emplace_back("field", string(change.field));
    out.members.emplace_back("value", change.value);
    return out;
}

// The editor's marks with none set, as a component's item.
const json5::Value& no_marks() {
    static const json5::Value item = [] {
        auto out = reflect::to_json5(EditorState{});
        out.members.insert(out.members.begin(), {"type", string("EditorState")});
        return out;
    }();
    return item;
}

std::string state_name(const json5::Value& state) {
    const auto* name = state.find("name");
    return name && name->is_string() ? name->string : std::string();
}

bool state_active(const json5::Value& state) {
    const auto* active = state.find("active");
    return !(active && active->is_boolean() && !active->boolean);
}

// What `now` has otherwise than `was`.
std::vector<PrefabOverride> difference(const json5::Value& was, const json5::Value& now, const std::vector<ObjectId>& object) {
    std::vector<PrefabOverride> out;
    const auto add = [&](const std::string_view component, const std::string_view field, json5::Value value) {
        out.push_back({.object = object, .component = std::string(component), .field = std::string(field), .value = std::move(value)});
    };
    if (state_name(was) != state_name(now)) add({}, "name", string(state_name(now)));
    if (state_active(was) != state_active(now)) add({}, "active", boolean(state_active(now)));
    const auto* had = was.find("components");
    const auto* have = now.find("components");
    if (have && have->is_array())
        for (const auto& item : have->items) {
            const auto type = component_type(item);
            if (type.empty() || type == "Prefab" || count_of(now, type) > 1 || count_of(was, type) > 1) continue;
            const auto* before = component_of(was, type);
            // Hidden and shown again: nothing changed.
            if (!before && type == "EditorState" && same(item, no_marks())) continue;
            if (!before) {
                auto value = item;
                std::erase_if(value.members, [](const auto& m) { return m.first == "type"; });
                add(type, {}, std::move(value));
                continue;
            }
            for (const auto& [name, value] : item.members) {
                if (name == "type") continue;
                const auto* old = before->find(name);
                if (!old || !same_field(type, name, *old, value)) add(type, name, value);
            }
        }
    if (had && had->is_array())
        for (const auto& item : had->items) {
            const auto type = component_type(item);
            if (!type.empty() && type != "Prefab" && count_of(now, type) == 0) add(type, {}, json5::Value{});
        }
    return out;
}

// The parts of `copy` under `object`.
void collect_parts(const Object& copy, const Object& object, std::vector<ObjectId>& out) {
    for (const auto* child : object.children()) {
        const auto* part = child->get<PrefabPart>();
        if (!part || part->copy != copy.id()) continue;
        out.push_back(child->id());
        collect_parts(copy, *child, out);
    }
}

// The bytes of the character that begins there, 0: no UTF-8 as Windows
// takes it (std::filesystem throws on any other).
std::size_t utf8_character(const std::string_view text, const std::size_t at) {
    const auto lead = static_cast<unsigned char>(text[at]);
    const std::size_t length = lead < 0x80 ? 1 : lead >= 0xC2 && lead <= 0xDF ? 2 : lead >= 0xE0 && lead <= 0xEF ? 3 : lead >= 0xF0 && lead <= 0xF4 ? 4 : 0;
    if (length == 0 || at + length > text.size()) return 0;
    for (std::size_t i = 1; i < length; ++i) {
        const auto next = static_cast<unsigned char>(text[at + i]);
        // (Not in more bytes than it takes, no half of a pair, none past the last.)
        const unsigned char low = i > 1 ? 0x80 : lead == 0xE0 ? 0xA0 : lead == 0xF0 ? 0x90 : 0x80;
        const unsigned char high = i > 1 ? 0xBF : lead == 0xED ? 0x9F : lead == 0xF4 ? 0x8F : 0xBF;
        if (next < low || next > high) return 0;
    }
    return length;
}

bool whole_utf8(const std::string_view text) {
    for (std::size_t at = 0; at < text.size();) {
        const auto length = utf8_character(text, at);
        if (length == 0) return false;
        at += length;
    }
    return true;
}

bool of_kind(const PrefabObjects& objects, const PrefabProblem::Kind kind) {
    return std::any_of(objects.problems.begin(), objects.problems.end(), [&](const PrefabProblem& problem) { return problem.kind == kind; });
}

} // namespace

bool prefab_file(const std::string_view path) {
    const auto key = prefab_key(path);
    if (key.size() <= prefab_suffix.size() || !key.ends_with(prefab_suffix) || !whole_utf8(path)) return false;
    return !key.starts_with('/') && key.find(':') == std::string::npos && ("/" + key).find("/../") == std::string::npos;
}

std::string prefab_name(const std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    auto name = std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
    if (name.size() > prefab_suffix.size() && prefab_key(name).ends_with(prefab_suffix)) name.resize(name.size() - prefab_suffix.size());
    return name;
}

std::string prefab_shown(const std::string_view path) {
    std::string out;
    out.reserve(path.size());
    for (std::size_t at = 0; at < path.size();) {
        const auto length = utf8_character(path, at);
        if (length > 0) out += path.substr(at, length);
        else out += '?';
        at += (std::max)(length, std::size_t{1});
    }
    return out;
}

std::string prefab_path(const std::string_view path) {
    std::string out;
    out.reserve(path.size());
    for (std::size_t at = 0; at <= path.size();) {
        auto end = path.find_first_of("/\\", at);
        if (end == std::string_view::npos) end = path.size();
        const auto part = path.substr(at, end - at);
        // (A rooted one stays rooted: no prefab's.)
        if (part.empty() ? at == 0 && end < path.size() : part != ".") {
            out += part;
            if (end < path.size()) out += '/';
        }
        at = end + 1;
    }
    return out;
}

std::string prefab_key(const std::string_view path) {
    return core::fold_case(prefab_path(path));
}

const Object* prefab_copy(const Object& object) {
    if (const auto* part = object.get<PrefabPart>()) return object.scene().find(part->copy);
    return object.get<Prefab>() ? &object : nullptr;
}

Object* prefab_copy(Object& object) {
    return const_cast<Object*>(prefab_copy(static_cast<const Object&>(object)));
}

Object* prefab_part(Object& copy, const std::vector<ObjectId>& object) {
    const auto is_it = [&](const Object& candidate) {
        const auto* part = candidate.get<PrefabPart>();
        return part && part->copy == copy.id() && part->object == object;
    };
    if (object.empty()) return nullptr;
    // Under its own id, but for a clash.
    if (auto* first = copy.scene().find(part_id(copy.id(), object)); first && is_it(*first)) return first;
    std::vector<ObjectId> all;
    collect_parts(copy, copy, all);
    for (const auto id : all)
        if (auto* one = copy.scene().find(id); one && is_it(*one)) return one;
    return nullptr;
}

std::vector<PrefabOverride> overrides_of(const Prefab& prefab) {
    std::vector<PrefabOverride> out;
    for (const auto& [name, value] : prefab.unknown) {
        if (name != "overrides" || !value.is_array()) continue;
        out.reserve(out.size() + value.items.size());
        for (const auto& item : value.items) out.push_back(read_override(item));
    }
    return out;
}

void set_overrides(Prefab& prefab, const std::vector<PrefabOverride>& overrides) {
    std::erase_if(prefab.unknown, [](const auto& m) { return m.first == "overrides"; });
    if (overrides.empty()) return;
    json5::Value list;
    list.kind = json5::Kind::array;
    list.items.reserve(overrides.size());
    for (const auto& change : overrides) list.items.push_back(override_item(change));
    prefab.unknown.emplace_back("overrides", std::move(list));
}

std::string prefab_problem_text(const PrefabProblem& problem) {
    const auto name = "the prefab " + prefab_shown(problem.prefab);
    switch (problem.kind) {
    case PrefabProblem::Kind::missing: return name + " is not in Content";
    case PrefabProblem::Kind::broken: return name + " does not read: " + problem.detail;
    case PrefabProblem::Kind::loop: return name + " is inside itself: " + problem.detail;
    case PrefabProblem::Kind::deep: return name + " has more than " + std::to_string(prefab_depth_limit) + " prefabs one inside another";
    case PrefabProblem::Kind::large: return name + " has more than " + std::to_string(prefab_parts_limit) + " objects";
    }
    return {};
}

const PrefabObjects::Part* PrefabObjects::find(const std::vector<ObjectId>& object) const {
    const auto it = std::find_if(parts.begin(), parts.end(), [&](const Part& part) { return part.object == object; });
    return it == parts.end() ? nullptr : &*it;
}

std::shared_ptr<const PrefabObjects> PrefabLibrary::get(const std::string& path) {
    const auto key = prefab_key(path);
    if (const auto it = made_.find(key); it != made_.end()) return it->second;
    std::vector<std::string> inside;
    auto made = make(path, inside);
    made_[key] = made;
    return made;
}

std::shared_ptr<const PrefabObjects> PrefabLibrary::made(const std::string& path) const {
    const auto it = made_.find(prefab_key(path));
    return it == made_.end() ? nullptr : it->second;
}

void PrefabLibrary::changed(const std::string& path) {
    const auto key = prefab_key(path);
    std::erase_if(made_, [&](const auto& entry) {
        return entry.first == key
               || std::any_of(entry.second->uses.begin(), entry.second->uses.end(), [&](const std::string& used) { return prefab_key(used) == key; });
    });
}

std::shared_ptr<const PrefabObjects> PrefabLibrary::make(const std::string& path, std::vector<std::string>& inside) {
    auto out = std::make_shared<PrefabObjects>();
    out->uses.push_back(path);
    const auto key = prefab_key(path);
    if (const auto it = std::find_if(inside.begin(), inside.end(), [&](const std::string& up) { return prefab_key(up) == key; }); it != inside.end()) {
        std::string chain;
        for (auto up = it; up != inside.end(); ++up) chain += *up + " > ";
        out->problems.push_back({PrefabProblem::Kind::loop, path, chain + path});
        return out;
    }
    // Past the limits there is no copy at all, whatever comes first in it.
    const auto refused = [&](PrefabProblem problem) {
        out->parts.clear();
        out->problems.clear();
        out->problems.push_back(std::move(problem));
        return out;
    };
    const auto depth_limit = static_cast<std::size_t>(prefab_depth_limit);
    if (inside.size() >= depth_limit) return refused({PrefabProblem::Kind::deep, path, {}});
    const auto source = path.empty() ? Source{.missing = true} : !whole_utf8(path) ? Source{.error = "its name is not UTF-8"} : read_(path);
    if (!source.scene) {
        out->problems.push_back({source.missing ? PrefabProblem::Kind::missing : PrefabProblem::Kind::broken, path, source.error});
        return out;
    }
    inside.push_back(path);
    // Its copies' parts are made here again, with the outer overrides.
    std::map<ObjectId, int> made;
    std::map<std::string, std::shared_ptr<const PrefabObjects>> met; // by prefab_key: several copies of one here
    for (const Object* object : source.scene->ordered()) {
        if (derived(*object)) continue;
        PrefabObjects::Part part;
        part.object = {object->id()};
        if (object->parent()) {
            const auto up = made.find(object->parent()->id());
            if (up == made.end()) continue;
            part.parent = up->second;
        }
        part.state = part_state(*object);
        part.hash = hash_of(part.state);
        const int self = static_cast<int>(out->parts.size());
        made.emplace(object->id(), self);
        out->parts.push_back(std::move(part));
        const auto* copy = object->get<Prefab>();
        if (!copy) continue;
        // One made ready before, unless it is made of what it is inside of.
        const auto& inner_path = copy->file.path;
        const auto inner_key = prefab_key(inner_path);
        auto& inner = met[inner_key];
        if (const auto it = inner ? made_.end() : made_.find(inner_key); it != made_.end()) {
            const auto& uses = it->second->uses;
            const bool loop = std::any_of(uses.begin(), uses.end(), [&](const std::string& used) {
                return std::any_of(inside.begin(), inside.end(), [&](const std::string& up) { return prefab_key(up) == prefab_key(used); });
            });
            if (!loop) inner = it->second;
        }
        if (!inner) {
            inner = make(inner_path, inside);
            // (What these are depends on what it is inside of here.)
            if (!of_kind(*inner, PrefabProblem::Kind::loop) && !of_kind(*inner, PrefabProblem::Kind::deep)) made_[inner_key] = inner;
        }
        for (const auto& used : inner->uses)
            if (std::none_of(out->uses.begin(), out->uses.end(), [&](const std::string& had) { return prefab_key(had) == prefab_key(used); }))
                out->uses.push_back(used);
        out->depth = (std::max)(out->depth, inner->depth + 1);
        // (The first such ends it: a hundred ways down are not all walked.)
        const bool deep = out->depth > prefab_depth_limit || of_kind(*inner, PrefabProblem::Kind::deep);
        if (deep || out->parts.size() + inner->parts.size() > prefab_parts_limit) {
            inside.pop_back();
            return refused({deep ? PrefabProblem::Kind::deep : PrefabProblem::Kind::large, path, {}});
        }
        const auto changes = overrides_of(*copy);
        const int first = static_cast<int>(out->parts.size());
        for (const auto& inner_part : inner->parts) {
            auto copied = inner_part;
            copied.object.insert(copied.object.begin(), object->id());
            copied.parent = inner_part.parent < 0 ? self : first + inner_part.parent;
            bool any = false;
            for (const auto& change : changes)
                if (!change.kept && change.object == inner_part.object) any = apply_override(copied.state, change) || any;
            if (any) {
                // As an object has it: every field, the values as they are kept.
                Scene scratch;
                auto& one = scratch.create({});
                object_state_from_json5(one, copied.state, *registry_);
                copied.state = part_state(one);
                copied.hash = hash_of(copied.state);
            }
            out->parts.push_back(std::move(copied));
        }
        for (const auto& problem : inner->problems) add_problem(out->problems, problem);
    }
    inside.pop_back();
    return out;
}

void set_part(Object& part, const json5::Value& state, const Object& copy, const std::vector<ObjectId>& object, const std::uint64_t made,
              const Registry& registry) {
    const auto* had = part.get<MstsLink>();
    const bool linked = had != nullptr;
    const auto tile_x = had ? had->tile_x : 0, tile_z = had ? had->tile_z : 0;
    const auto uid = had ? had->uid : 0;
    object_state_from_json5(part, state, registry);
    if (linked) {
        auto& link = part.add<MstsLink>();
        link.tile_x = tile_x;
        link.tile_z = tile_z;
        link.uid = uid;
    }
    auto& mark = part.add<PrefabPart>();
    mark.copy = copy.id();
    mark.object = object;
    mark.made = made;
}

Expanded expand_prefab(Object& copy, const PrefabGet& get, const Registry& registry) {
    Expanded out;
    auto& scene = copy.scene();
    std::vector<ObjectId> had;
    collect_parts(copy, copy, had);
    const auto* prefab = copy.get<Prefab>();
    std::shared_ptr<const PrefabObjects> objects = prefab ? get(prefab->file.path) : nullptr;
    std::set<ObjectId> there;
    if (objects) {
        out.problems = objects->problems;
        const auto changes = overrides_of(*prefab);
        std::vector<Object*> made(objects->parts.size(), nullptr);
        std::vector<std::size_t> placed(objects->parts.size() + 1, 0); // how many each has under it, the copy's first
        for (std::size_t i = 0; i < objects->parts.size(); ++i) {
            const auto& part = objects->parts[i];
            Object* parent = part.parent < 0 ? &copy : made[static_cast<std::size_t>(part.parent)];
            const auto index = placed[static_cast<std::size_t>(part.parent + 1)]++;
            // Its id, or the next free one when another object has it.
            auto id = part_id(copy.id(), part.object);
            Object* object = nullptr;
            const PrefabPart* marker = nullptr;
            for (;; id = id >= max_object_id ? 1 : id + 1) {
                object = scene.find(id);
                marker = object ? object->get<PrefabPart>() : nullptr;
                if (!object) break;
                if (marker && marker->copy == copy.id() && marker->object == part.object) break;
            }
            // As the prefab has it, with this copy's overrides.
            json5::Value own;
            bool changed = false;
            for (const auto& change : changes) {
                if (change.kept || change.object != part.object) continue;
                if (own.is_null()) own = part.state;
                changed = apply_override(own, change) || changed;
            }
            const auto made_of = changed ? hash_of(own) : part.hash;
            if (!object) object = &scene.create({}, parent, id);
            if (object->parent() != parent || parent->children()[(std::min)(index, parent->children().size() - 1)] != object)
                scene.set_parent(*object, parent, index);
            if (!marker || marker->made != made_of) {
                set_part(*object, changed ? own : part.state, copy, part.object, made_of, registry);
                out.made.push_back(object);
            }
            made[i] = object;
            there.insert(id);
        }
    }
    for (const auto id : had) {
        if (there.contains(id)) continue;
        if (auto* object = scene.find(id)) {
            scene.destroy(*object);
            ++out.gone;
        }
    }
    return out;
}

Expanded expand_prefabs(Scene& scene, const PrefabGet& get, const Registry& registry) {
    Expanded out;
    std::vector<Object*> copies;
    for (auto* object : scene.ordered())
        if (object->get<Prefab>() && !object->get<PrefabPart>()) copies.push_back(object);
    for (auto* copy : copies) {
        auto one = expand_prefab(*copy, get, registry);
        out.made.insert(out.made.end(), one.made.begin(), one.made.end());
        out.gone += one.gone;
        for (const auto& problem : one.problems) add_problem(out.problems, problem);
    }
    return out;
}

bool keep_part_changes(Object& part, const PrefabGet& get) {
    const auto* marker = part.get<PrefabPart>();
    auto* copy = marker ? part.scene().find(marker->copy) : nullptr;
    auto* prefab = copy ? copy->get<Prefab>() : nullptr;
    if (!prefab) return false;
    const auto objects = get(prefab->file.path);
    const auto* from = objects ? objects->find(marker->object) : nullptr;
    if (!from) return false;
    const auto now = part_state(part);
    auto fresh = difference(from->state, now, marker->object);
    // One the part has still, though its prefab has the same by now: the
    // prefab changed again, this copy keeps its own.
    const auto still_so = [&](const PrefabOverride& change) {
        if (std::any_of(fresh.begin(), fresh.end(), [&](const PrefabOverride& f) { return f.component == change.component && (f.field == change.field || f.field.empty()); }))
            return false;
        if (change.component.empty())
            return change.field == "name" ? change.value.is_string() && change.value.string == state_name(now)
                                          : change.field == "active" && change.value.is_boolean() && change.value.boolean == state_active(now);
        const auto* item = component_of(now, change.component);
        const auto* value = item && !change.field.empty() ? item->find(change.field) : nullptr;
        return value && same_field(change.component, change.field, change.value, *value);
    };
    const auto had = overrides_of(*prefab);
    std::vector<PrefabOverride> next;
    std::size_t at = std::numeric_limits<std::size_t>::max();
    for (const auto& change : had) {
        if (change.kept || change.object != marker->object) {
            next.push_back(change);
            continue;
        }
        at = (std::min)(at, next.size());
        // A component this copy put on or took off itself is whole its own,
        // the prefab having it, or not, by now too.
        if (!change.component.empty() && change.field.empty() && change.component != "Transform" && change.component != "Prefab") {
            const auto in_prefab = count_of(from->state, change.component), here = count_of(now, change.component);
            if (change.value.is_null() && in_prefab == 0 && here == 0) {
                next.push_back(change);
                continue;
            }
            if (change.value.is_object() && in_prefab == 1 && here == 1) {
                const auto* item = component_of(now, change.component);
                const bool as_it_was = std::all_of(change.value.members.begin(), change.value.members.end(), [&](const auto& m) {
                    const auto* value = item->find(m.first);
                    return m.first == "type" || (value && same_field(change.component, m.first, m.second, *value));
                });
                const auto of_it = [&](const PrefabOverride& f) { return f.component == change.component; };
                if (as_it_was || std::any_of(fresh.begin(), fresh.end(), of_it)) {
                    std::erase_if(fresh, of_it);
                    next.push_back(change);
                    if (!as_it_was) {
                        next.back().value = *item;
                        std::erase_if(next.back().value.members, [](const auto& m) { return m.first == "type"; });
                    }
                    continue;
                }
            }
        }
        // One that does nothing now: a field of a component not there.
        if (change.component == "Prefab" || still_so(change)
            || (!change.component.empty() && !change.field.empty() && count_of(from->state, change.component) == 0 && count_of(now, change.component) == 0))
            next.push_back(change);
    }
    next.insert(next.begin() + static_cast<std::ptrdiff_t>((std::min)(at, next.size())), std::make_move_iterator(fresh.begin()),
                std::make_move_iterator(fresh.end()));
    const bool equal = had.size() == next.size() && std::equal(had.begin(), had.end(), next.begin(), [](const PrefabOverride& a, const PrefabOverride& b) {
                           return json5::write(override_item(a)) == json5::write(override_item(b));
                       });
    if (equal) return false;
    set_overrides(*prefab, next);
    return true;
}

bool keep_part_places(Prefab& copy, const PrefabObjects& was, const PrefabObjects& now, const std::string_view in, const std::span<const ObjectId> moved,
                      const Registry& registry) {
    auto changes = overrides_of(copy);
    const auto of_place = [](const PrefabOverride& change) { return !change.kept && change.component == "Transform" && !change.field.empty(); };
    const std::set<ObjectId> went(moved.begin(), moved.end());
    if (std::none_of(changes.begin(), changes.end(), [&](const PrefabOverride& change) { return of_place(change) && went.contains(change.object.back()); })) return false;
    const auto key = prefab_key(in);
    // The parts moved this copy has a place of its own for, in the prefab's
    // order: a parent's new place first.
    std::vector<const PrefabObjects::Part*> parts;
    for (const auto& part : now.parts) {
        if (!went.contains(part.object.back())) continue;
        if (std::none_of(changes.begin(), changes.end(), [&](const PrefabOverride& change) { return of_place(change) && change.object == part.object; })) continue;
        // (An id is its own prefab's: the one it is inside of is that one.)
        const std::vector<ObjectId> within(part.object.begin(), part.object.end() - 1);
        const auto* inner = within.empty() ? nullptr : now.find(within);
        const auto* item = inner ? component_of(inner->state, "Prefab") : nullptr;
        const auto* file = item ? item->find("prefab") : nullptr;
        if (prefab_key(within.empty() ? copy.file.path : file && file->is_string() ? file->string : std::string()) == key && was.find(part.object)) parts.push_back(&part);
    }
    if (parts.empty()) return false;
    // A part with those above it, each as this copy has it.
    Scene scratch;
    const auto stand = [&](const PrefabObjects& objects, const PrefabObjects::Part& part) -> Object& {
        std::vector<const PrefabObjects::Part*> up{&part};
        while (up.back()->parent >= 0) up.push_back(&objects.parts[static_cast<std::size_t>(up.back()->parent)]);
        Object* object = nullptr;
        for (auto it = up.rbegin(); it != up.rend(); ++it) {
            auto state = (*it)->state;
            for (const auto& change : changes)
                if (of_place(change) && change.object == (*it)->object) apply_override(state, change);
            object = &scratch.create({}, object);
            object_state_from_json5(*object, state, registry);
        }
        return *object;
    };
    std::vector<Pose> places;
    for (const auto* part : parts) places.push_back(world_pose(stand(was, *was.find(part->object))));
    bool any = false;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& part = *parts[i];
        auto& object = stand(now, part);
        set_world_pose(object, places[i]);
        auto fresh = difference(part.state, part_state(object), part.object);
        std::erase_if(fresh, [&](const PrefabOverride& change) { return !of_place(change); });
        // Where they were in the list; a value the same but for its last
        // bits as it was.
        const auto first = std::find_if(changes.begin(), changes.end(), [&](const PrefabOverride& change) { return of_place(change) && change.object == part.object; });
        const auto at = first - changes.begin();
        std::vector<PrefabOverride> had;
        for (auto it = first; it != changes.end();) {
            if (of_place(*it) && it->object == part.object) {
                had.push_back(std::move(*it));
                it = changes.erase(it);
            } else {
                ++it;
            }
        }
        for (auto& change : fresh)
            for (const auto& before : had)
                if (before.field == change.field && same_field(change.component, change.field, before.value, change.value)) change.value = before.value;
        any = any || fresh.size() != had.size()
              || !std::equal(fresh.begin(), fresh.end(), had.begin(), [](const PrefabOverride& a, const PrefabOverride& b) { return a.field == b.field && same(a.value, b.value); });
        changes.insert(changes.begin() + at, std::make_move_iterator(fresh.begin()), std::make_move_iterator(fresh.end()));
    }
    if (any) set_overrides(copy, changes);
    return any;
}

std::unique_ptr<Scene> plain_objects(const std::span<const Object* const> objects, const PrefabGet& get, const Registry& registry) {
    auto out = std::make_unique<Scene>();
    // What a copy inside a prefab has otherwise than its own one: its parts
    // are the outer copy's there.
    const auto inner_changes = [&](const Object& object, const PrefabPart& part, const PrefabObjects& own) {
        std::vector<PrefabOverride> changes;
        auto* copy = object.scene().find(part.copy);
        for (const auto& one : own.parts) {
            auto way = part.object;
            way.insert(way.end(), one.object.begin(), one.object.end());
            const auto* now = copy ? prefab_part(*copy, way) : nullptr;
            if (!now) continue;
            for (auto& change : difference(one.state, part_state(*now), one.object)) changes.push_back(std::move(change));
        }
        return changes;
    };
    const auto chosen_above = [&](const Object* object) {
        for (const Object* up = object->parent(); up; up = up->parent())
            if (std::find(objects.begin(), objects.end(), up) != objects.end()) return true;
        return false;
    };
    const auto add = [&](const auto& self, const Object& object, Object* parent) -> Object* {
        // What the editor makes of a model it makes again (its lamps).
        if (derived(object) && !object.get<PrefabPart>()) return nullptr;
        const auto* part = object.get<PrefabPart>();
        const auto* prefab = object.get<Prefab>();
        auto& made = out->create({}, parent);
        auto state = object_to_json5(object);
        if (part)
            if (auto* components = member(state, "components"))
                std::erase_if(components->items, [](const json5::Value& item) {
                    const auto type = component_type(item);
                    return type == "MstsLink" || type == "PrefabPart";
                });
        object_state_from_json5(made, state, registry);
        if (part && prefab)
            if (const auto own = get(prefab->file.path)) set_overrides(*made.get<Prefab>(), inner_changes(object, *part, *own));
        // A copy's parts come with it as its prefab has them (one inside a
        // prefab: those with a longer way than its own).
        for (const auto* child : object.children()) {
            const auto* under = child->get<PrefabPart>();
            if (prefab && under && (!part || under->object.size() > part->object.size())) continue;
            self(self, *child, &made);
        }
        return &made;
    };
    for (const auto* object : objects)
        if (object && !chosen_above(object))
            if (auto* root = add(add, *object, nullptr)) set_world_pose(*root, world_pose(*object));
    return out;
}

bool apply_override(json5::Value& state, const PrefabOverride& change) {
    // What a copy inside is of is its own prefab's to say.
    if (change.kept || change.component == "Prefab" || !state.is_object()) return false;
    if (change.component.empty()) {
        if (change.field == "name" && change.value.is_string()) {
            if (auto* name = member(state, "name")) *name = change.value;
            else state.members.insert(state.members.begin(), {"name", change.value});
            return true;
        }
        if (change.field == "active" && change.value.is_boolean()) {
            std::erase_if(state.members, [](const auto& m) { return m.first == "active"; });
            if (!change.value.boolean) state.members.emplace_back("active", change.value);
            return true;
        }
        return false;
    }
    auto* components = member(state, "components");
    if (!components || !components->is_array()) return false;
    const auto it = std::find_if(components->items.begin(), components->items.end(),
                                 [&](const json5::Value& item) { return component_type(item) == change.component; });
    const bool there = it != components->items.end();
    if (change.field.empty()) {
        if (change.value.is_null()) {
            if (!there || change.component == "Transform") return false;
            components->items.erase(it);
            return true;
        }
        if (!change.value.is_object()) return false;
        auto item = change.value;
        std::erase_if(item.members, [](const auto& m) { return m.first == "type"; });
        item.members.insert(item.members.begin(), {"type", string(change.component)});
        if (there) *it = std::move(item);
        else components->items.push_back(std::move(item));
        return true;
    }
    if (!there) return false;
    if (auto* value = member(*it, change.field)) *value = change.value;
    else it->members.emplace_back(change.field, change.value);
    return true;
}

std::vector<PrefabOverride> apply_to_prefab(Scene& prefab, const std::vector<PrefabOverride>& overrides, const Registry& registry,
                                            const std::function<void(Object&)>& before) {
    std::vector<PrefabOverride> left;
    for (const auto& change : overrides) {
        // The editor's own marks (hidden, locked) are this copy's.
        auto* object = change.kept || change.object.empty() || change.component == "EditorState" ? nullptr : prefab.find(change.object.front());
        if (!object || derived(*object)) {
            left.push_back(change);
            continue;
        }
        if (change.object.size() == 1) {
            auto state = object_to_json5(*object);
            if (!apply_override(state, change)) {
                left.push_back(change);
                continue;
            }
            if (before) before(*object);
            object_state_from_json5(*object, state, registry);
            continue;
        }
        // Of a prefab inside it: its copy there has it.
        auto* copy = object->get<Prefab>();
        if (!copy) {
            left.push_back(change);
            continue;
        }
        if (before) before(*object);
        auto inner = change;
        inner.object.erase(inner.object.begin());
        auto list = overrides_of(*copy);
        std::erase_if(list, [&](const PrefabOverride& had) {
            return !had.kept && had.object == inner.object && had.component == inner.component
                   && (had.field == inner.field || (inner.field.empty() && !inner.component.empty()));
        });
        list.push_back(std::move(inner));
        set_overrides(*copy, list);
    }
    return left;
}

void bake_prefabs(Scene& scene) {
    for (auto* object : scene.ordered()) {
        if (const auto* part = object->get<PrefabPart>()) object->remove(*part);
        if (const auto* prefab = object->get<Prefab>()) object->remove(*prefab);
    }
}

} // namespace openrts::scene
