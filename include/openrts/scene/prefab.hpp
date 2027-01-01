// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Prefabs (docs/scene.md, "Prefabs"): a scene used as an object of another
// one. An object with a Prefab component is a copy of the scene its file
// holds, put where the object is:
//
//     { type: "Prefab", prefab: "Prefabs/platform.prefab.json5", overrides: [
//         { object: 4503599627370517, component: "Light", field: "intensity", value: 0.5 },
//     ] }
//
// Its parts, the prefab's objects under it, are made when the scene is read
// (expand_prefabs) and never written into it (derived()): the prefab
// changed, every copy follows, but for its own overrides. A part's id is
// made of the copy's id and its own in the prefab, so it is the same at
// every reading. A prefab in a prefab goes with it; a prefab inside itself
// is refused. The build makes the parts plain objects (bake_prefabs): the
// game and the server know no prefabs.

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/core/json5.hpp>
#include <openrts/scene/scene.hpp>

namespace openrts::scene {

struct Prefab;
struct PrefabPart;
void describe(reflect::Type<Prefab>& type);
void describe(reflect::Type<PrefabPart>& type);

inline constexpr std::string_view prefab_suffix = ".prefab.json5";
// "Prefabs/lamp.prefab.json5", its letters of either case; not one that
// leaves Content ("../lamp.prefab.json5"), nor one that is not UTF-8 (a
// scene saved in another code page: no file's path is made of it).
[[nodiscard]] bool prefab_file(std::string_view path);
// Its name for the lists: "lamp".
[[nodiscard]] std::string prefab_name(std::string_view path);
// As it may be told: "?" for each byte that is no UTF-8.
[[nodiscard]] std::string prefab_shown(std::string_view path);
// One file, one spelling: '/' between, no "//" and no "./"; its letters and
// a ".." stay.
[[nodiscard]] std::string prefab_path(std::string_view path);
// Two spellings of one path: its key (prefab_path, the case folded).
[[nodiscard]] std::string prefab_key(std::string_view path);

// A copy is not made past these (PrefabProblem::deep, large): so many
// prefabs one inside another, so many objects in one.
inline constexpr int prefab_depth_limit = 32;
inline constexpr std::size_t prefab_parts_limit = 100'000;

// A copy of a prefab. Its overrides are kept as the file has them (in
// Component::unknown): overrides_of() and set_overrides().
struct Prefab final : ComponentOf<Prefab> {
    AssetPath file; // from the project's Content/: "Prefabs/platform.prefab.json5"
};

// A part of a copy: made of an object of its prefab, never written.
struct PrefabPart final : ComponentOf<PrefabPart> {
    ObjectId copy{};              // the copy it is a part of (the outermost one)
    std::vector<ObjectId> object; // which object of the prefab, as PrefabOverride::object
    std::uint64_t made{};         // what it was made of: the same again is left as it is
};

// The copy a part belongs to, or the object itself when it is a copy; null:
// neither.
[[nodiscard]] Object* prefab_copy(Object& object);
[[nodiscard]] const Object* prefab_copy(const Object& object);
// A copy's part made of this object of its prefab (PrefabOverride::object);
// null: it has none.
[[nodiscard]] Object* prefab_part(Object& copy, const std::vector<ObjectId>& object);

// What one object of a copy has otherwise than its prefab.
struct PrefabOverride {
    // The copies inside the prefab on the way to it, then the object: their
    // ids in the prefabs they are of.
    std::vector<ObjectId> object;
    std::string component; // "": the object's own field ("name", "active")
    std::string field;     // "": the whole component, its fields in `value` (null: taken off)
    core::json5::Value value;
    // An entry this build does not know: all of it in `value`, written back
    // as it was.
    bool kept = false;
};
[[nodiscard]] std::vector<PrefabOverride> overrides_of(const Prefab& prefab);
// An empty list leaves no "overrides" in the file.
void set_overrides(Prefab& prefab, const std::vector<PrefabOverride>& overrides);

// Why a prefab's copy is not whole.
struct PrefabProblem {
    enum class Kind : std::uint8_t {
        missing, // no such file
        broken,  // it does not read (`detail`: why, with the place)
        loop,    // it is inside itself (`detail`: "a > b > a")
        deep,    // more prefabs one inside another than prefab_depth_limit
        large,   // more objects than prefab_parts_limit
    } kind = Kind::missing;
    std::string prefab; // its path
    std::string detail;
};
[[nodiscard]] std::string prefab_problem_text(const PrefabProblem& problem);

// A prefab's objects with those of the prefabs inside it: what a copy of it
// is made of.
struct PrefabObjects {
    struct Part {
        std::vector<ObjectId> object; // as PrefabOverride::object
        int parent = -1;              // the part it is under; -1: the copy itself
        core::json5::Value state;     // its name, active and components, as the scene's file has them
        std::uint64_t hash{};         // of the state
    };
    std::vector<Part> parts;             // each before those under it, brothers in their order
    std::vector<std::string> uses;       // the prefabs in it, itself first (their paths as first met)
    std::vector<PrefabProblem> problems; // what is not in it
    int depth = 1;                       // prefabs one inside another: itself alone 1
    [[nodiscard]] const Part* find(const std::vector<ObjectId>& object) const;
};

// The prefabs used, each made ready once.
class PrefabLibrary {
public:
    // A prefab's scene (null: `missing`, or it does not read: `error`).
    struct Source {
        const Scene* scene = nullptr;
        bool missing = false;
        std::string error;
    };
    using Read = std::function<Source(const std::string& path)>;

    PrefabLibrary(const Registry& registry, Read read) : registry_(&registry), read_(std::move(read)) {}

    [[nodiscard]] std::shared_ptr<const PrefabObjects> get(const std::string& path);
    // As it was made ready last (null: it was not, or its scene changed).
    [[nodiscard]] std::shared_ptr<const PrefabObjects> made(const std::string& path) const;
    // Its scene changed: it and those it is in are made ready again.
    void changed(const std::string& path);
    void clear() { made_.clear(); }

private:
    const Registry* registry_;
    Read read_;
    std::map<std::string, std::shared_ptr<const PrefabObjects>> made_; // by prefab_key

    [[nodiscard]] std::shared_ptr<const PrefabObjects> make(const std::string& path, std::vector<std::string>& inside);
};

using PrefabGet = std::function<std::shared_ptr<const PrefabObjects>(const std::string& path)>;

struct Expanded {
    std::vector<PrefabProblem> problems;
    std::vector<Object*> made; // the parts made or made again
    std::size_t gone = 0;      // those deleted
};
// The parts of one copy (an object with a Prefab, no part itself): made,
// those there already made again where they are otherwise, those no longer
// in the prefab deleted. They come first among the copy's children.
Expanded expand_prefab(Object& copy, const PrefabGet& get, const Registry& registry);
// Of every copy in the scene.
Expanded expand_prefabs(Scene& scene, const PrefabGet& get, const Registry& registry);
// One part of `copy` made as `state` says (its prefab's object, the
// overrides in it), its link to a tile's UiD kept.
void set_part(Object& part, const core::json5::Value& state, const Object& copy, const std::vector<ObjectId>& object, std::uint64_t made,
              const Registry& registry);

// What `part` has otherwise than its prefab's object, into its copy's
// overrides, in place of those it had for it; an entry that does nothing
// now (its component is no longer there) is kept, one the prefab has the
// same by now too, while the part has it. False: they are the same. A place
// less than a thousandth of a millimetre off is the same place.
bool keep_part_changes(Object& part, const PrefabGet& get);

// Objects of the prefab `in` went under another parent in its own scene
// (`moved`: their ids there): the places a copy has of its own for them are
// measured from their parents, so they are made anew, each part staying
// where it is in this copy. `was` and `now`: the copy's prefab before and
// after (`in` itself, or one it is in). False: nothing to make.
bool keep_part_places(Prefab& copy, const PrefabObjects& was, const PrefabObjects& now, std::string_view in, std::span<const ObjectId> moved,
                      const Registry& registry);

// The objects with all under them as plain ones of their own, a copy's parts
// too (a part duplicated or copied): each a root where it is in its scene. A
// copy inside a prefab stays a copy of its own prefab, with what it has
// otherwise there.
[[nodiscard]] std::unique_ptr<Scene> plain_objects(std::span<const Object* const> objects, const PrefabGet& get, const Registry& registry);

// An override as the prefab's own scene would have it: put into `state` (an
// object as object_to_json5 gives it). False: there is nothing to put it on.
bool apply_override(core::json5::Value& state, const PrefabOverride& change);

// The copies' overrides into the prefab itself: each to its object in
// `prefab`'s scene, one of a prefab inside it to that one's copy there.
// Those with nowhere to go are given back. `before` is told of each object
// before it changes (the undo's).
[[nodiscard]] std::vector<PrefabOverride> apply_to_prefab(Scene& prefab, const std::vector<PrefabOverride>& overrides, const Registry& registry,
                                                          const std::function<void(Object&)>& before = {});

// The parts plain objects, the copies too: as a route is built.
void bake_prefabs(Scene& scene);

} // namespace openrts::scene
