// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/scene/block.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/scene/scene.hpp>

#include <algorithm>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace openrts::scene {

void describe(reflect::Type<Transform>& type) {
    type.name("Transform");
    type.field("position", &Transform::position, {.label = "Position", .unit = "m", .replicated = true});
    type.field("rotation", &Transform::rotation, {.label = "Rotation", .replicated = true});
    type.field("scale", &Transform::scale, {.label = "Scale", .replicated = true});
}

void describe(reflect::Type<Model>& type) {
    type.name("Model");
    type.field("file", &Model::file, {.label = "Model file", .replicated = true, .asset = "model"});
}

void describe(reflect::Type<Light>& type) {
    type.name("Light");
    type.field("colour", &Light::colour, {.label = "Colour", .min = 0.0, .colour = true, .replicated = true});
    type.field("intensity", &Light::intensity, {.label = "Intensity", .min = 0.0, .replicated = true});
    type.field("range", &Light::range, {.label = "Reach", .unit = "m", .min = 0.0, .replicated = true});
    type.field("half_angle", &Light::half_angle, {.label = "Half angle", .unit = "°", .min = 0.0, .max = 90.0, .replicated = true});
    type.choice("kind", &Light::kind, {{LightKind::cone, "cone"}, {LightKind::sphere, "sphere"}}, {.label = "Kind", .replicated = true});
}

void describe(reflect::Type<ModelLamp>& type) {
    type.name("ModelLamp");
    // Its place in the model's list, the editor's to keep.
    type.property("index", [](const ModelLamp& m) { return m.index; }, {.label = "Index among the model's lamps", .internal = true});
    type.field("name", &ModelLamp::name, {.label = "Name", .replicated = true});
    type.field("colour", &ModelLamp::colour, {.label = "Colour", .min = 0.0, .max = 1.0, .colour = true, .replicated = true});
    type.field("alpha", &ModelLamp::alpha, {.label = "Alpha", .min = 0.0, .max = 1.0, .replicated = true});
    type.field("flags", &ModelLamp::flags, {.label = "Flags", .replicated = true});
    type.field("aim", &ModelLamp::aim, {.label = "Aimed at, this far", .unit = "m", .min = 0.0, .replicated = true});
    type.field("radius", &ModelLamp::radius, {.label = "Radius there", .unit = "m", .min = 0.0, .replicated = true});
    type.field("distance", &ModelLamp::distance, {.label = "Lit within", .unit = "m", .min = 0.0, .replicated = true});
    type.field("attenuation", &ModelLamp::attenuation, {.label = "Attenuation: start, length (shares), kind", .replicated = true});
    type.field("spot_exponent", &ModelLamp::spot_exponent, {.label = "Spot exponent", .min = 0.0, .replicated = true});
    type.field("source_radius", &ModelLamp::source_radius, {.label = "Source radius", .unit = "m", .min = 0.0, .replicated = true});
    type.field("auto_when_world_lit", &ModelLamp::auto_when_world_lit, {.label = "Lit when the world is at most this lit", .min = 0.0, .replicated = true});
    type.field("light_fade", &ModelLamp::light_fade, {.label = "Fade", .unit = "s", .min = 0.0, .replicated = true});
    type.field("array_count", &ModelLamp::array_count, {.label = "Lamps in a row", .replicated = true});
    type.field("array_step", &ModelLamp::array_step, {.label = "Step of the row", .unit = "m", .replicated = true});
    type.field("candela", &ModelLamp::candela, {.label = "Candela", .min = 0.0, .replicated = true});
    type.field("lumens", &ModelLamp::lumens, {.label = "Lumens", .min = 0.0, .replicated = true});
    type.field("kelvin", &ModelLamp::kelvin, {.label = "Colour temperature, K", .min = 0.0, .replicated = true});
    type.field("shadow_priority", &ModelLamp::shadow_priority, {.label = "Shadow priority", .min = 0.0, .max = 5.0, .replicated = true});
}

bool derived(const Object& object) {
    return object.get<ModelLamp>() || object.get<PrefabPart>();
}

void describe(reflect::Type<MstsLink>& type) {
    type.name("MstsLink");
    type.field("tile_x", &MstsLink::tile_x, {.label = "Tile X", .replicated = true});
    type.field("tile_z", &MstsLink::tile_z, {.label = "Tile Z", .replicated = true});
    type.field("uid", &MstsLink::uid, {.label = "UiD", .replicated = true});
}

void describe(reflect::Type<EditorState>& type) {
    type.name("EditorState");
    type.field("hidden", &EditorState::hidden, {.label = "Hidden in the editor"});
    type.field("locked", &EditorState::locked, {.label = "Locked"});
    type.field("note", &EditorState::note, {.label = "Note"});
}

bool editor_only(const reflect::TypeInfo& type) noexcept {
    return &type == &reflect::type_of<EditorState>();
}

bool strip_editor_only(Scene& scene) {
    bool any = false;
    for (auto* object : scene.ordered()) {
        std::vector<const Component*> gone;
        for (const auto& component : object->components())
            if (editor_only(component->type())) gone.push_back(component.get());
        for (const auto* component : gone) any = object->remove(*component) || any;
    }
    return any;
}

void register_scene_components(Registry& registry) {
    registry.add<Transform>();
    registry.add<Model>();
    registry.add<Light>();
    registry.add<MstsLink>();
    registry.add<EditorState>();
    registry.add<ModelLamp>();
    registry.add<Prefab>();
    registry.add<Block>();
}

const reflect::TypeInfo& Unknown::type() const noexcept {
    static const reflect::TypeInfo none;
    return none;
}

// Object

Object::Object(Scene& scene, const ObjectId id) : scene_(&scene), id_(id) {
    auto transform = std::make_unique<Transform>();
    transform_ = transform.get();
    transform->object_ = this;
    components_.push_back(std::move(transform));
}

Component* Object::find(const std::string_view type_name) const noexcept {
    for (const auto& component : components_) {
        if (component->type_name() == type_name) return component.get();
    }
    return nullptr;
}

Component& Object::add(std::unique_ptr<Component> component) {
    // One of each known type; unknown ones as they were read.
    if (!component->type().name.empty()) {
        for (const auto& had : components_) {
            if (&had->type() == &component->type()) return *had;
        }
    }
    component->object_ = this;
    components_.push_back(std::move(component));
    return *components_.back();
}

bool Object::remove(const Component& component) {
    if (&component == transform_) return false;
    const auto it = std::find_if(components_.begin(), components_.end(),
                                 [&](const std::unique_ptr<Component>& had) { return had.get() == &component; });
    if (it == components_.end()) return false;
    components_.erase(it);
    return true;
}

// Scene

Scene::Scene() : random_(std::random_device{}()) {}

Scene::~Scene() = default;

ObjectId Scene::new_id() {
    for (;;) {
        const ObjectId id = random_() & max_object_id;
        if (id != 0 && !objects_.contains(id)) return id;
    }
}

Object& Scene::create(std::string name, Object* parent, ObjectId id) {
    if (id == 0) id = new_id();
    if (id > max_object_id) throw std::invalid_argument("scene: an object id past 2^53");
    if (objects_.contains(id)) throw std::invalid_argument("scene: an object id taken");
    if (parent && &parent->scene() != this) throw std::invalid_argument("scene: a parent of another scene");
    auto made = std::unique_ptr<Object>(new Object(*this, id));
    Object& object = *made;
    object.name = std::move(name);
    objects_.emplace(id, std::move(made));
    object.parent_ = parent;
    (parent ? parent->children_ : roots_).push_back(&object);
    return object;
}

void Scene::destroy(Object& object) {
    // The children first, from the last.
    while (!object.children_.empty()) destroy(*object.children_.back());
    auto& siblings = object.parent_ ? object.parent_->children_ : roots_;
    siblings.erase(std::remove(siblings.begin(), siblings.end(), &object), siblings.end());
    objects_.erase(object.id_);
}

bool Scene::set_parent(Object& object, Object* parent, const std::size_t index) {
    if (&object.scene() != this || (parent && &parent->scene() != this)) return false;
    for (const Object* up = parent; up; up = up->parent_) {
        if (up == &object) return false;
    }
    auto& siblings = object.parent_ ? object.parent_->children_ : roots_;
    siblings.erase(std::remove(siblings.begin(), siblings.end(), &object), siblings.end());
    object.parent_ = parent;
    auto& now = parent ? parent->children_ : roots_;
    now.insert(now.begin() + static_cast<std::ptrdiff_t>((std::min)(index, now.size())), &object);
    return true;
}

bool Scene::arrange(Object* parent, const std::span<const std::pair<std::size_t, Object*>> at) {
    auto& now = parent ? parent->children_ : roots_;
    if (std::all_of(at.begin(), at.end(), [&](const auto& p) { return p.first < now.size() && now[p.first] == p.second; })) return false;
    std::unordered_set<const Object*> placed;
    for (const auto& [_, object] : at) placed.insert(object);
    std::vector<Object*> order;
    order.reserve(now.size());
    auto rest = now.begin();
    const auto next_other = [&] {
        while (rest != now.end() && placed.contains(*rest)) ++rest;
        return rest != now.end();
    };
    for (const auto& [index, object] : at) {
        while (order.size() < index && next_other()) order.push_back(*rest++);
        order.push_back(object);
    }
    while (next_other()) order.push_back(*rest++);
    now = std::move(order);
    return true;
}

std::size_t Object::index() const noexcept {
    const std::span<Object* const> siblings = parent_ ? std::span<Object* const>(parent_->children_) : scene_->roots();
    const auto it = std::find(siblings.begin(), siblings.end(), this);
    return static_cast<std::size_t>(it - siblings.begin());
}

bool Object::active_in_hierarchy() const noexcept {
    for (const Object* up = this; up; up = up->parent_)
        if (!up->active) return false;
    return true;
}

Pose world_pose(const Object& object) {
    const auto& t = object.transform();
    Pose pose{t.position, t.rotation, t.scale};
    for (const Object* up = object.parent(); up; up = up->parent()) {
        const auto& p = up->transform();
        const glm::dquat turn(p.rotation);
        pose.position = p.position + turn * (glm::dvec3(p.scale) * pose.position);
        pose.rotation = p.rotation * pose.rotation;
        pose.scale = p.scale * pose.scale;
    }
    return pose;
}

void set_world_pose(Object& object, const Pose& pose) {
    auto& t = object.transform();
    if (!object.parent()) {
        t.position = pose.position;
        t.rotation = pose.rotation;
        t.scale = pose.scale;
        return;
    }
    const auto parent = world_pose(*object.parent());
    const glm::dquat back = glm::inverse(glm::dquat(parent.rotation));
    const glm::dvec3 scale(parent.scale);
    t.position = (back * (pose.position - parent.position)) / glm::max(glm::abs(scale), glm::dvec3(1e-9)) * glm::sign(scale);
    t.rotation = glm::normalize(glm::inverse(parent.rotation) * pose.rotation);
    t.scale = pose.scale / glm::max(glm::abs(parent.scale), glm::vec3(1e-6f)) * glm::sign(parent.scale);
}

Object* Scene::find(const ObjectId id) const noexcept {
    const auto it = objects_.find(id);
    return it == objects_.end() ? nullptr : it->second.get();
}

std::vector<Object*> Scene::ordered() const {
    std::vector<Object*> out;
    out.reserve(objects_.size());
    std::vector<Object*> stack(roots_.rbegin(), roots_.rend());
    while (!stack.empty()) {
        Object* object = stack.back();
        stack.pop_back();
        out.push_back(object);
        const auto children = object->children();
        stack.insert(stack.end(), children.rbegin(), children.rend());
    }
    return out;
}

// Registry

void Registry::add(const reflect::TypeInfo& type, Make make) {
    for (auto& had : entries_) {
        if (had.type->name == type.name) {
            had = {&type, std::move(make)};
            return;
        }
    }
    entries_.push_back({&type, std::move(make)});
}

void Registry::renamed(const std::string_view old_name, const std::string_view name) {
    renamed_.emplace_back(std::string(old_name), std::string(name));
}

const Registry::Entry* Registry::entry(std::string_view name) const noexcept {
    for (const auto& [old_name, now] : renamed_) {
        if (old_name == name) {
            name = now;
            break;
        }
    }
    for (const auto& had : entries_) {
        if (had.type->name == name) return &had;
    }
    return nullptr;
}

const reflect::TypeInfo* Registry::find(const std::string_view name) const noexcept {
    const auto* had = entry(name);
    return had ? had->type : nullptr;
}

std::unique_ptr<Component> Registry::make(const std::string_view name) const {
    const auto* had = entry(name);
    return had ? had->make() : nullptr;
}

std::vector<const reflect::TypeInfo*> Registry::types() const {
    std::vector<const reflect::TypeInfo*> out;
    for (const auto& had : entries_) out.push_back(had.type);
    std::sort(out.begin(), out.end(), [](const auto* a, const auto* b) { return a->name < b->name; });
    return out;
}

} // namespace openrts::scene
