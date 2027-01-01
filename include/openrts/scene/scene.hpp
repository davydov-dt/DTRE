// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Editor scenes: objects and components (docs/scene.md; the editor's step
// 2.1, docs/editor.md). A scene is what one file holds: objects in a tree,
// each with its components, every one with a Transform. Components are C++
// types described once for the reflection (reflect/reflect.hpp): the files,
// undo and later the inspector, the Luau handles and the network come from
// that description. Not a runtime ECS: the game builds its own structures
// from a scene, as it does from .w and .eng now.

#include <cstdint>
#include <functional>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <openrts/core/json5.hpp>
#include <openrts/reflect/reflect.hpp>

namespace openrts::scene {

class Object;
class Scene;
struct Transform;
void describe(reflect::Type<Transform>& type);

// Stable, written in the file; new ones random below 2^53 (a JSON5 number
// holds them exactly), so two people adding objects to copies of one scene
// do not clash. 0 is none.
using ObjectId = std::uint64_t;
inline constexpr ObjectId max_object_id = (ObjectId{1} << 53) - 1;

using reflect::AssetPath;
using reflect::ObjectRef;

class Component {
public:
    Component() = default;
    Component(const Component&) = delete;
    Component& operator=(const Component&) = delete;
    virtual ~Component() = default;

    // Its description (an unknown type's is empty).
    [[nodiscard]] virtual const reflect::TypeInfo& type() const noexcept = 0;
    // The name in the file ("Light"; an unknown type's as it was read).
    [[nodiscard]] virtual std::string_view type_name() const noexcept { return type().name; }
    // The described object itself, for the reflection's members.
    [[nodiscard]] virtual void* data() noexcept = 0;
    [[nodiscard]] const void* data() const noexcept { return const_cast<Component*>(this)->data(); }

    [[nodiscard]] Object* object() const noexcept { return object_; }

    // The members the file had and this build's type does not (a newer
    // build's, a field since removed): written back after its own, as they
    // were read. An unknown type's members are all here.
    std::vector<std::pair<std::string, core::json5::Value>> unknown;

private:
    friend class Object;
    Object* object_ = nullptr;
};

// A component type: struct Light final : scene::ComponentOf<Light> {...},
// with describe(reflect::Type<Light>&) beside it.
template <typename T>
class ComponentOf : public Component {
public:
    [[nodiscard]] const reflect::TypeInfo& type() const noexcept override { return reflect::type_of<T>(); }
    [[nodiscard]] void* data() noexcept override { return static_cast<T*>(this); }
};

// Where an object is under its parent: position in metres (double: a
// route's scene in the route's metres keeps its millimetres), rotation (the
// one applied; x, y, z, w in the file), scale.
struct Transform final : ComponentOf<Transform> {
    glm::dvec3 position{0.0};
    glm::quat rotation = glm::identity<glm::quat>();
    glm::vec3 scale{1.0f};
};

// A component of a type this build does not know (a plugin missing, a newer
// build's): kept as it was read and written back as it was (Unity's
// "missing script").
class Unknown final : public Component {
public:
    explicit Unknown(std::string type_name) : name_(std::move(type_name)) {}
    [[nodiscard]] const reflect::TypeInfo& type() const noexcept override;
    [[nodiscard]] std::string_view type_name() const noexcept override { return name_; }
    [[nodiscard]] void* data() noexcept override { return this; }

private:
    std::string name_;
};

class Object {
public:
    Object(const Object&) = delete;
    Object& operator=(const Object&) = delete;

    [[nodiscard]] ObjectId id() const noexcept { return id_; }
    std::string name;
    bool active = true;

    [[nodiscard]] Scene& scene() const noexcept { return *scene_; }
    [[nodiscard]] Object* parent() const noexcept { return parent_; }
    // In order (the file's, the hierarchy's).
    [[nodiscard]] std::span<Object* const> children() const noexcept { return children_; }
    // Its place among its parent's children (or the roots).
    [[nodiscard]] std::size_t index() const noexcept;
    // Active, and every parent too.
    [[nodiscard]] bool active_in_hierarchy() const noexcept;

    [[nodiscard]] Transform& transform() noexcept { return *transform_; }
    [[nodiscard]] const Transform& transform() const noexcept { return *transform_; }

    // In order; the Transform first.
    [[nodiscard]] std::span<const std::unique_ptr<Component>> components() const noexcept { return components_; }
    // By the name in the file (an unknown type's too); null when it has none.
    [[nodiscard]] Component* find(std::string_view type_name) const noexcept;

    template <typename T>
    [[nodiscard]] T* get() const noexcept {
        for (const auto& component : components_) {
            if (&component->type() == &reflect::type_of<T>()) return static_cast<T*>(component->data());
        }
        return nullptr;
    }
    // One of each type: the one it has when it has one.
    template <typename T>
    T& add() {
        if (auto* had = get<T>()) return *had;
        return static_cast<T&>(add(std::make_unique<T>()));
    }
    // A component made by the registry (or an Unknown). A known type it has
    // already: the one it has, the new one dropped.
    Component& add(std::unique_ptr<Component> component);
    // Not the Transform. False: not one of its own.
    bool remove(const Component& component);

private:
    friend class Scene;
    Object(Scene& scene, ObjectId id);

    Scene* scene_;
    ObjectId id_;
    Object* parent_ = nullptr;
    std::vector<Object*> children_;
    std::vector<std::unique_ptr<Component>> components_;
    Transform* transform_ = nullptr;
};

class Scene {
public:
    Scene();
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
    ~Scene();

    // id 0: a new random one. An id taken or out of range throws.
    Object& create(std::string name, Object* parent = nullptr, ObjectId id = 0);
    // With its children.
    void destroy(Object& object);
    // Moves it under `parent` (null: a root), at `index` among its children
    // (past the end: last); a place in its own subtree, or another scene's
    // object, refused (false).
    bool set_parent(Object& object, Object* parent, std::size_t index = static_cast<std::size_t>(-1));
    // Children of `parent` (null: the roots) put at these indices, given in
    // their order; the others keep theirs around them. False: they were
    // there already.
    bool arrange(Object* parent, std::span<const std::pair<std::size_t, Object*>> at);

    [[nodiscard]] Object* find(ObjectId id) const noexcept;
    [[nodiscard]] std::span<Object* const> roots() const noexcept { return roots_; }
    [[nodiscard]] std::size_t size() const noexcept { return objects_.size(); }
    // Every object, each before its children, in the hierarchy's order (as
    // the file has them).
    [[nodiscard]] std::vector<Object*> ordered() const;

    // A random id below 2^53 no object here has.
    [[nodiscard]] ObjectId new_id();
    // Room for this many objects (a file being read).
    void reserve(std::size_t count) { objects_.reserve(count); }

private:
    std::unordered_map<ObjectId, std::unique_ptr<Object>> objects_;
    std::vector<Object*> roots_;
    std::mt19937_64 random_;
};

// Where an object is in its scene's space: its parents' transforms with
// its own (a root's is its own, to the bit).
struct Pose {
    glm::dvec3 position{0.0};
    glm::quat rotation = glm::identity<glm::quat>();
    glm::vec3 scale{1.0f};
};
[[nodiscard]] Pose world_pose(const Object& object);
// Sets its Transform so that its pose in the scene's space is `pose`.
void set_world_pose(Object& object, const Pose& pose);

// Type name → how to make it: the loader makes components by it, the
// editor's "Add component" lists it. Filled by explicit calls
// (register_scene_components; a plugin's own), no static initialisation.
class Registry {
public:
    // A function, or a closure (a mod's component class: its description).
    using Make = std::function<std::unique_ptr<Component>()>;

    template <typename T>
    void add() {
        add(reflect::type_of<T>(), []() -> std::unique_ptr<Component> { return std::make_unique<T>(); });
    }
    void add(const reflect::TypeInfo& type, Make make);
    // A type renamed: files with the old name still read.
    void renamed(std::string_view old_name, std::string_view name);

    // By its name or an old one; null when not known.
    [[nodiscard]] const reflect::TypeInfo* find(std::string_view name) const noexcept;
    [[nodiscard]] std::unique_ptr<Component> make(std::string_view name) const;
    // By name.
    [[nodiscard]] std::vector<const reflect::TypeInfo*> types() const;

private:
    struct Entry {
        const reflect::TypeInfo* type;
        Make make;
    };
    [[nodiscard]] const Entry* entry(std::string_view name) const noexcept;

    std::vector<Entry> entries_;
    std::vector<std::pair<std::string, std::string>> renamed_;
};

} // namespace openrts::scene
