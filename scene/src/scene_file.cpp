// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/scene/scene_file.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <string>

#include <openrts/reflect/binary.hpp>
#include <openrts/scene/components.hpp>

namespace openrts::scene {

namespace json5 = core::json5;

namespace {

constexpr std::string_view format_name = "openrts.scene";
// A component longer than this on one line is written a member per line.
constexpr std::size_t line_limit = 160;

json5::Value number(const double value) {
    json5::Value out;
    out.kind = json5::Kind::number;
    out.number = value;
    return out;
}

json5::Value string(const std::string_view text) {
    json5::Value out;
    out.kind = json5::Kind::string;
    out.string = text;
    return out;
}

json5::Value component_to_json5(const Component& component) {
    json5::Value out = reflect::to_json5(component.type(), component.data());
    out.members.insert(out.members.begin(), {"type", string(component.type_name())});
    for (const auto& kept : component.unknown) out.members.push_back(kept);
    return out;
}

// A whole id in 1 .. 2^53 - 1.
bool object_id(const json5::Value& value, ObjectId& out) {
    if (!value.is_number() || !(value.number >= 1.0 && value.number <= static_cast<double>(max_object_id)) ||
        value.number != std::floor(value.number))
        return false;
    out = static_cast<ObjectId>(value.number);
    return true;
}

std::string place(const json5::Value& value) {
    return value.line > 0 ? value.where() + ": " : std::string();
}

json5::Value object_item(const Object& object) {
    json5::Value item;
    item.kind = json5::Kind::object;
    item.members.emplace_back("id", number(static_cast<double>(object.id())));
    item.members.emplace_back("name", string(object.name));
    if (object.parent()) item.members.emplace_back("parent", number(static_cast<double>(object.parent()->id())));
    if (!object.active) {
        json5::Value off;
        off.kind = json5::Kind::boolean;
        item.members.emplace_back("active", off);
    }
    json5::Value components;
    components.kind = json5::Kind::array;
    for (const auto& component : object.components()) components.items.push_back(component_to_json5(*component));
    item.members.emplace_back("components", std::move(components));
    return item;
}

// An object's components as `components` lists them: the Transform its own,
// a known type made by the registry, an unknown one kept.
void read_components(Object& object, const json5::Value& components, const Registry& registry, std::vector<std::string>& warnings) {
    const auto who = [&object] { return "object " + std::to_string(object.id()) + ": "; };
    if (!components.is_array()) {
        warnings.push_back(who() + place(components) + "components: an array [ ] expected");
        return;
    }
    bool transform_read = false;
    for (const auto& item : components.items) {
        const auto* type = item.is_object() ? item.find("type") : nullptr;
        if (!type || !type->is_string()) {
            warnings.push_back(who() + place(item) + "a component { type: \"…\", … } expected: left out");
            continue;
        }
        Component* component = nullptr;
        const auto* known = registry.find(type->string);
        // A newer build's version of the type: kept whole as it was read, as
        // a type not known is (reading what this build knows of it and
        // writing that back under this build's version would lose the rest).
        if (known && known != &object.transform().type() && reflect::stored_version(*known, item) > known->version) {
            warnings.push_back(who() + place(item) + known->name + " version " + std::to_string(reflect::stored_version(*known, item)) +
                               " is a newer openRTS's (this one reads up to " + std::to_string(known->version) + "): kept as it is");
            known = nullptr;
        }
        // The Transform is every object's own, the registry's or not.
        if (known ? known == &object.transform().type() : type->string == "Transform") {
            if (transform_read) {
                warnings.push_back(who() + place(item) + "Transform twice: the later left out");
                continue;
            }
            transform_read = true;
            component = &object.transform();
        } else if (auto made = known ? registry.make(type->string) : nullptr) {
            const auto* kept = made.get();
            component = &object.add(std::move(made));
            if (component != kept) {
                warnings.push_back(who() + place(item) + known->name + " twice: the later left out");
                continue;
            }
        } else {
            // Not known: kept as it was read.
            component = &object.add(std::make_unique<Unknown>(type->string));
        }
        reflect::Reading reading{.issues = {}, .unknown = &component->unknown, .skip = "type"};
        reflect::from_json5(component->type(), component->data(), item, reading);
        for (auto& issue : reading.issues) warnings.push_back(who() + issue);
    }
}

} // namespace

namespace {

// An object as save_scene writes it, `last` of them or not (JSON has no
// comma after the last one).
void write_object(std::string& out, const Object& of, const bool strict, const bool last) {
    const json5::WriteOptions write{.strict = strict};
    const auto key = [&](const std::string_view name) { return json5::key(name, strict) + ": "; };
    // JSON5: a comma after every item (diffs that read); JSON: between them.
    const auto comma = [&](const std::size_t i, const std::size_t count) {
        return !strict || i + 1 < count ? "," : "";
    };
    const auto object = object_item(of);
    out += "    { ";
    const json5::Value* components = nullptr;
    for (const auto& [name, value] : object.members) {
        if (name == "components") {
            components = &value;
            continue;
        }
        out += key(name) + json5::write(value, write) + ", ";
    }
    out += key("components") + "[\n";
    for (std::size_t c = 0; c < components->items.size(); ++c) {
        const auto& component = components->items[c];
        const auto line = json5::write(component, write);
        if (line.size() + 8 <= line_limit || component.members.size() < 2) {
            out += "        " + line + comma(c, components->items.size()) + "\n";
            continue;
        }
        out += "        {\n";
        const auto* type = component.find("type");
        const bool copy = type && type->is_string() && type->string == "Prefab";
        const bool block = type && type->is_string() && type->string == "Block";
        for (std::size_t m = 0; m < component.members.size(); ++m) {
            const auto& [name, value] = component.members[m];
            // A line each: what a copy changed, a block's faces.
            if (((copy && name == "overrides") || (block && (name == "faces" || name == "rounds") && !value.items.empty())) && value.is_array()) {
                out += "          " + key(name) + "[\n";
                for (std::size_t n = 0; n < value.items.size(); ++n)
                    out += "            " + json5::write(value.items[n], write) + comma(n, value.items.size()) + "\n";
                out += std::string("          ]") + comma(m, component.members.size()) + "\n";
                continue;
            }
            out += "          " + key(name) + json5::write(value, write) + comma(m, component.members.size()) + "\n";
        }
        out += std::string("        }") + comma(c, components->items.size()) + "\n";
    }
    out += std::string("    ]}") + (strict && last ? "" : ",") + "\n";
}

} // namespace

json5::Value scene_to_json5(const Scene& scene) {
    json5::Value objects;
    objects.kind = json5::Kind::array;
    const auto ordered = scene.ordered();
    objects.items.reserve(ordered.size());
    for (const Object* object : ordered)
        if (!derived(*object)) objects.items.push_back(object_item(*object));
    json5::Value root;
    root.kind = json5::Kind::object;
    root.members.emplace_back("format", string(format_name));
    root.members.emplace_back("version", number(scene_format_version));
    root.members.emplace_back("objects", std::move(objects));
    return root;
}

std::string save_scene(const Scene& scene, const SaveOptions& options) {
    std::vector<const Object*> objects;
    for (const Object* object : scene.ordered())
        if (!derived(*object)) objects.push_back(object);
    std::string out = scene_text_head(options);
    for (std::size_t i = 0; i < objects.size(); ++i) write_object(out, *objects[i], options.strict, i + 1 == objects.size());
    out += scene_text_foot(options);
    return out;
}

std::string scene_text_head(const SaveOptions& options) {
    const auto key = [&](const std::string_view name) { return json5::key(name, options.strict) + ": "; };
    std::string out;
    if (!options.strict) out += "// openRTS scene\n";
    out += "{\n";
    out += "  " + key("format") + json5::quote(format_name) + ",\n";
    out += "  " + key("version") + std::to_string(scene_format_version) + ",\n";
    out += "  " + key("objects") + "[\n";
    return out;
}

std::string scene_text_object(const Object& object) {
    std::string out;
    if (!derived(object)) write_object(out, object, false, false);
    return out;
}

std::string scene_text_foot(const SaveOptions& options) {
    return std::string("  ]") + (options.strict ? "" : ",") + "\n}\n";
}

LoadResult scene_from_json5(const json5::Value& tree, const Registry& registry) {
    LoadResult result;
    const auto fail = [&](const json5::Value& at, const std::string& what) {
        result.scene.reset();
        result.error = place(at) + what;
        return std::move(result);
    };
    if (!tree.is_object()) return fail(tree, "an object { } expected");
    const auto* format = tree.find("format");
    if (!format || !format->is_string() || format->string != format_name)
        return fail(format ? *format : tree, "not an openRTS scene (format: \"openrts.scene\" expected)");
    const auto* version = tree.find("version");
    if (!version || !version->is_number() || version->number < 1.0 || version->number != std::floor(version->number))
        return fail(version ? *version : tree, "version: a whole number from 1 expected");
    if (version->number > scene_format_version)
        return fail(*version, "made by a newer openRTS (scene version " + json5::number(version->number) +
                                  ", this one reads up to " + std::to_string(scene_format_version) + ")");
    const auto* objects = tree.find("objects");
    if (!objects || !objects->is_array()) return fail(objects ? *objects : tree, "objects: an array [ ] expected");

    result.scene = std::make_unique<Scene>();
    Scene& scene = *result.scene;
    scene.reserve(objects->items.size());
    auto& warnings = result.warnings;

    // The objects first; a parent after its child is found once all are made.
    struct Read {
        Object* object;
        const json5::Value* source;
        const json5::Value* parent;
    };
    std::vector<Read> read;
    read.reserve(objects->items.size());
    for (const auto& item : objects->items) {
        if (!item.is_object()) return fail(item, "an object { } expected");
        const auto* id_value = item.find("id");
        ObjectId id = 0;
        if (!id_value || !object_id(*id_value, id))
            return fail(id_value ? *id_value : item, "id: a whole number from 1 to 2^53 - 1 expected");
        if (scene.find(id)) return fail(*id_value, "id " + std::to_string(id) + " twice");
        std::string name;
        if (const auto* value = item.find("name")) {
            if (value->is_string()) name = value->string;
            else warnings.push_back("object " + std::to_string(id) + ": " + place(*value) + "name: a string expected");
        }
        // Under its parent at once when it came before (as saved files have
        // it); else a root till all are made.
        const auto* parent = item.find("parent");
        if (parent && parent->is_null()) parent = nullptr;
        ObjectId parent_id = 0;
        Object* up = parent && object_id(*parent, parent_id) ? scene.find(parent_id) : nullptr;
        Object& object = scene.create(std::move(name), up, id);
        if (const auto* value = item.find("active")) {
            if (value->is_boolean()) object.active = value->boolean;
            else warnings.push_back("object " + std::to_string(id) + ": " + place(*value) + "active: true or false expected");
        }
        read.push_back({&object, &item, up ? nullptr : parent});
    }

    for (const auto& [object, source, parent] : read) {
        if (!parent) continue;
        const auto who = [object] { return "object " + std::to_string(object->id()) + ": "; };
        ObjectId id = 0;
        Object* found = object_id(*parent, id) ? scene.find(id) : nullptr;
        if (!found) warnings.push_back(who() + place(*parent) + "parent " + json5::write(*parent) + " not found: made a root");
        else if (!scene.set_parent(*object, found))
            warnings.push_back(who() + place(*parent) + "parent " + std::to_string(id) + " is under it: made a root");
    }

    for (const auto& [object, source, parent] : read) {
        if (const auto* components = source->find("components")) read_components(*object, *components, registry, warnings);
    }
    return result;
}

json5::Value object_to_json5(const Object& object) {
    auto item = object_item(object);
    item.members.emplace_back("index", number(static_cast<double>(object.index())));
    return item;
}

Object* object_from_json5(Scene& scene, const json5::Value& state, const Registry& registry, std::vector<std::string>* warnings) {
    const auto* id_value = state.is_object() ? state.find("id") : nullptr;
    ObjectId id = 0;
    if (!id_value || !object_id(*id_value, id)) return nullptr;
    Object* parent = nullptr;
    if (const auto* p = state.find("parent"); p && !p->is_null()) {
        ObjectId parent_id = 0;
        if (object_id(*p, parent_id)) parent = scene.find(parent_id);
    }
    std::size_t index = static_cast<std::size_t>(-1);
    if (const auto* i = state.find("index"); i && i->is_number() && i->number >= 0.0) index = static_cast<std::size_t>(i->number);
    Object* object = scene.find(id);
    if (!object) {
        object = &scene.create({}, parent, id);
        if (index != static_cast<std::size_t>(-1)) scene.set_parent(*object, parent, index);
    } else if (object->parent() != parent || (index != static_cast<std::size_t>(-1) && object->index() != index)) {
        scene.set_parent(*object, parent, index);
    }
    object_state_from_json5(*object, state, registry, warnings);
    return object;
}

void object_state_from_json5(Object& object, const json5::Value& state, const Registry& registry, std::vector<std::string>* warnings) {
    std::vector<std::string> ignored;
    auto& said = warnings ? *warnings : ignored;
    const auto* name = state.find("name");
    object.name = name && name->is_string() ? name->string : std::string();
    const auto* active = state.find("active");
    object.active = !(active && active->is_boolean() && !active->boolean);
    // Its components as the state has them: the others off, the Transform
    // back to its defaults first (a member missing keeps what it has).
    std::vector<const Component*> gone;
    for (const auto& component : object.components())
        if (component.get() != &object.transform()) gone.push_back(component.get());
    for (const auto* component : gone) object.remove(*component);
    object.transform().position = glm::dvec3(0.0);
    object.transform().rotation = glm::identity<glm::quat>();
    object.transform().scale = glm::vec3(1.0f);
    object.transform().unknown.clear();
    if (const auto* components = state.find("components")) read_components(object, *components, registry, said);
}

json5::Value objects_to_json5(const std::span<const Object* const> roots) {
    json5::Value objects;
    objects.kind = json5::Kind::array;
    // A chosen object under another chosen one goes with that one.
    const auto chosen_above = [&](const Object* object) {
        for (const Object* up = object->parent(); up; up = up->parent())
            if (std::find(roots.begin(), roots.end(), up) != roots.end()) return true;
        return false;
    };
    for (const Object* root : roots) {
        if (chosen_above(root) || std::count(roots.begin(), roots.begin() + (std::find(roots.begin(), roots.end(), root) - roots.begin()), root))
            continue;
        std::vector<const Object*> stack{root};
        while (!stack.empty()) {
            const Object* object = stack.back();
            stack.pop_back();
            if (derived(*object)) continue; // the editor makes it again
            auto item = object_item(*object);
            // The list's roots have no parent in it.
            if (object == root)
                std::erase_if(item.members, [](const auto& member) { return member.first == "parent"; });
            objects.items.push_back(std::move(item));
            const auto children = object->children();
            stack.insert(stack.end(), children.rbegin(), children.rend());
        }
    }
    json5::Value root;
    root.kind = json5::Kind::object;
    root.members.emplace_back("format", string("openrts.objects"));
    root.members.emplace_back("version", number(scene_format_version));
    root.members.emplace_back("objects", std::move(objects));
    return root;
}

std::string save_objects(const std::span<const Object* const> roots, const SaveOptions& options) {
    return json5::write(objects_to_json5(roots), json5::WriteOptions{.strict = options.strict}) + "\n";
}

PasteResult paste_objects(Scene& scene, const json5::Value& list, const Registry& registry, Object* parent, std::size_t index) {
    PasteResult result;
    const auto* format = list.is_object() ? list.find("format") : nullptr;
    const auto* objects = list.is_object() ? list.find("objects") : nullptr;
    if (!format || !format->is_string() || (format->string != "openrts.objects" && format->string != format_name) || !objects
        || !objects->is_array()) {
        result.error = "not openRTS objects (format: \"openrts.objects\" expected)";
        return result;
    }
    if (parent && &parent->scene() != &scene) {
        result.error = "a parent of another scene";
        return result;
    }
    std::map<ObjectId, Object*> made;
    for (const auto& item : objects->items) {
        const auto* id_value = item.is_object() ? item.find("id") : nullptr;
        ObjectId old_id = 0;
        if (!id_value || !object_id(*id_value, old_id)) {
            result.warnings.push_back(place(item) + "an object without its id: left out");
            continue;
        }
        Object* up = nullptr;
        if (const auto* p = item.find("parent"); p && !p->is_null()) {
            ObjectId parent_id = 0;
            if (object_id(*p, parent_id))
                if (const auto it = made.find(parent_id); it != made.end()) up = it->second;
        }
        const bool root = up == nullptr;
        if (root) up = parent;
        std::string name;
        if (const auto* n = item.find("name"); n && n->is_string()) name = n->string;
        Object& object = scene.create(std::move(name), up);
        if (root) {
            scene.set_parent(object, up, index);
            if (index != static_cast<std::size_t>(-1)) ++index;
            result.roots.push_back(&object);
        }
        if (const auto* a = item.find("active"); a && a->is_boolean()) object.active = a->boolean;
        if (const auto* components = item.find("components")) read_components(object, *components, registry, result.warnings);
        made[old_id] = &object;
        result.all.push_back(&object);
    }
    return result;
}

PasteResult paste_objects(Scene& scene, const std::string_view text, const Registry& registry, Object* parent, const std::size_t index) {
    const auto parsed = json5::parse(text);
    if (!parsed.ok()) {
        PasteResult result;
        result.error = parsed.error;
        return result;
    }
    return paste_objects(scene, *parsed.value, registry, parent, index);
}

LoadResult load_scene(const std::string_view text, const Registry& registry) {
    const auto parsed = json5::parse(text);
    if (!parsed.ok()) {
        LoadResult result;
        result.error = parsed.error;
        return result;
    }
    return scene_from_json5(*parsed.value, registry);
}

std::vector<std::uint8_t> build_scene(const Scene& scene) {
    return reflect::binary::encode(scene_to_json5(scene));
}

LoadResult load_built_scene(const std::span<const std::uint8_t> bytes, const Registry& registry) {
    auto decoded = reflect::binary::decode(bytes);
    if (!decoded.ok()) {
        LoadResult result;
        result.error = decoded.error;
        return result;
    }
    return scene_from_json5(*decoded.value, registry);
}

} // namespace openrts::scene
