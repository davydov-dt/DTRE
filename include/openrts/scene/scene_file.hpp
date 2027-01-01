// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A scene's file (docs/scene.md, "The file"): <name>.scene.json5, the
// source the editor writes, and its built form (<name>.scene.json5.orc's
// data), the one the game reads. Both hold the same tree:
//
//     { format: "openrts.scene", version: 1, objects: [
//         { id: 4503599627370517, name: "Станция", components: [ { type: "Transform", ... }, ] },
//         { id: 1125899906842701, name: "Фонарь", parent: 4503599627370517, components: [ ... ] },
//     ] }
//
// Flat, the tree by `parent`, each object before its children in the
// hierarchy's order; every field written, defaults too; one line per
// component (a long one a member per line, a prefab's copy an override per
// line); what is not known (a type, a field) kept and written back as it
// was; what the editor makes of something else (derived()) left out.

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/core/json5.hpp>
#include <openrts/scene/scene.hpp>

namespace openrts::scene {

inline constexpr int scene_format_version = 1;

struct SaveOptions {
    // Plain JSON (MCP's): keys quoted, no comment, no comma after the last item.
    bool strict = false;
};

struct LoadResult {
    std::unique_ptr<Scene> scene;
    // Why the file did not load, with its line and column (a built one's
    // byte).
    std::string error;
    // A value of a wrong type or out of range (the default kept), a parent
    // not found (made a root), a component twice (the later left out): with
    // their places.
    std::vector<std::string> warnings;
    [[nodiscard]] bool ok() const noexcept { return scene != nullptr; }
};

// The tree both forms hold, and back.
[[nodiscard]] core::json5::Value scene_to_json5(const Scene& scene);
[[nodiscard]] LoadResult scene_from_json5(const core::json5::Value& tree, const Registry& registry);

[[nodiscard]] std::string save_scene(const Scene& scene, const SaveOptions& options = {});
// The same JSON5 in its parts, for one who makes it a little at a time: the
// head, each object's in Scene::ordered()'s order ("" for one that is not
// written), the foot.
[[nodiscard]] std::string scene_text_head(const SaveOptions& options = {});
[[nodiscard]] std::string scene_text_object(const Object& object);
[[nodiscard]] std::string scene_text_foot(const SaveOptions& options = {});
[[nodiscard]] LoadResult load_scene(std::string_view text, const Registry& registry);

// One object as the file holds it (its id, name, parent, active, its
// components; not its children) and its place among its parent's children
// (`index`): the editor's undo keeps these.
[[nodiscard]] core::json5::Value object_to_json5(const Object& object);
// Makes the object `state` describes, or makes the one there so: its name,
// active, parent and place (its parent missing: a root), its components
// (those `state` has not taken off, known ones set, unknown ones kept as
// given). Null when `state` is no object (no id).
Object* object_from_json5(Scene& scene, const core::json5::Value& state, const Registry& registry,
                          std::vector<std::string>* warnings = nullptr);
// The object made as `state` says but for its id and place (what a
// prefab's part has of its prefab's object).
void object_state_from_json5(Object& object, const core::json5::Value& state, const Registry& registry,
                             std::vector<std::string>* warnings = nullptr);

// Objects with their subtrees (a chosen object under another chosen one
// goes with it, once) as a list for the clipboard: { format:
// "openrts.objects", version: 1, objects: [...] }.
[[nodiscard]] core::json5::Value objects_to_json5(std::span<const Object* const> roots);
[[nodiscard]] std::string save_objects(std::span<const Object* const> roots, const SaveOptions& options = {});
// Puts such a list into `scene` under `parent` (null: roots) from `index`
// on (past the end: last), each with a new id (the parents among them
// following); returns the objects made, the list's roots first.
struct PasteResult {
    std::vector<Object*> roots;
    std::vector<Object*> all;
    std::string error;
    std::vector<std::string> warnings;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};
[[nodiscard]] PasteResult paste_objects(Scene& scene, const core::json5::Value& list, const Registry& registry, Object* parent,
                                        std::size_t index = static_cast<std::size_t>(-1));
[[nodiscard]] PasteResult paste_objects(Scene& scene, std::string_view text, const Registry& registry, Object* parent,
                                        std::size_t index = static_cast<std::size_t>(-1));

// The built form (reflect/binary.hpp): JSON5 → built → JSON5 gives the same text.
[[nodiscard]] std::vector<std::uint8_t> build_scene(const Scene& scene);
[[nodiscard]] LoadResult load_built_scene(std::span<const std::uint8_t> bytes, const Registry& registry);

} // namespace openrts::scene
