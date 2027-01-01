// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Stage 4 of the mods' API (docs/mods-api.md §6.3, §6.4): what the game and
// the editor read of the world's objects and the mods' component classes.
// The objects themselves, their handles and the classes' code live in the
// host (ModHost; mods/src/object_modules.cpp).

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <openrts/mods/catalog.hpp>
#include <openrts/mods/world_data.hpp>
#include <openrts/reflect/reflect.hpp>

namespace openrts::scene {
class Registry;
}

namespace openrts::mods {

// A world object as the game draws it at a player (ModHost::drawn_objects):
// one with a Model, active with its parents, its Visual visible. Its pose
// is the scene's (its parents' with its own) with its Visual on top.
// A node of a model posed by a mod (Visual:Node, after stage 6): in the
// node's own axes, after its shape's matrix (and its animation's pose when
// `animation` is from 0 to 1 of its own keys); `visible` false hides the
// node's own parts, its children still show.
struct DrawnNode {
    std::string name;                           // the shape's matrix name, any case
    std::array<float, 3> offset{0, 0, 0};       // m
    std::array<float, 4> rotation{0, 0, 0, 1};  // a quaternion x, y, z, w
    std::array<float, 3> scale{1, 1, 1};
    bool visible = true;
    float animation = -1.0f;                    // 0..1 of its animation; below 0 its rest
};

// A car's look changed by the mods at a player (ModHost::drawn_cars): its
// nodes posed, its colours (render.MaterialParam); the car by the mods' id
// (single player: the game's, a network game: its lasting number).
struct DrawnCar {
    std::uint64_t car{};
    std::vector<DrawnNode> nodes;
    std::array<float, 3> tint{1, 1, 1};     // its base colour times this
    std::array<float, 3> emission{0, 0, 0}; // linear light added
};

// The mods' post effects at a player, all of them in one (render.PostEffect):
// a grade (saturation, contrast round mid grey, brightness, a tint; 1 none)
// and the strongest vignette (0 none).
struct DrawnPost {
    float saturation = 1.0f, contrast = 1.0f, brightness = 1.0f;
    std::array<float, 3> tint{1, 1, 1};
    float vignette = 0.0f, vignette_radius = 0.8f;
    std::array<float, 3> vignette_colour{0, 0, 0};
};

// A mod's shader pass after the tone curve (render.PostEffect "Shader",
// docs/mods-api.md §1.17): its text checked (shaders.hpp), in the mods'
// order of making.
struct DrawnPostShader {
    std::uint64_t id{};    // the handle's
    std::string mod;       // its mod's id
    std::string path;      // in the mod ("client/shaders/rain.wgsl")
    std::shared_ptr<const std::string> body; // mod_shade's body
    std::uint64_t hash{};  // of the body
    std::array<std::array<float, 4>, 4> params{};
};

// How a mod has a world object's model with bones move (anim.Of,
// docs/mods-api.md §1.21): the graph that plays its clips, the parameters
// the mods set, the triggers they pulled.
struct DrawnAnimation {
    std::uint64_t key{};   // the animator's handle; the news of it come back by it
    std::string graph;     // a file of `files`; empty: beside the model, else its first clip
    std::shared_ptr<const core::Vfs> files;
    std::uint32_t seed{};
    std::vector<std::pair<std::string, float>> values; // a boolean 0 or 1
    std::vector<std::pair<std::string, std::uint32_t>> fired; // how many times since it was made
};

// What the game says back of one (ModHost::animations_said), each frame.
struct AnimationNews {
    std::uint64_t key{};
    bool of_server = false; // as DrawnObject's
    bool ready = false;    // its model is in, its graph does
    std::string error;     // why it does not play
    // Given when they are first known and when the graph is read again.
    struct Parameter {
        std::string name;
        enum class Type : std::uint8_t { number, integer, boolean, trigger } type = Type::number;
        float otherwise = 0.0f;
        std::optional<float> min, max;
    };
    struct About {
        std::vector<Parameter> parameters;
        std::vector<std::string> clips;
    };
    std::shared_ptr<const About> about;
    // Its machines' states: ("body", "walk"), the first the graph's first.
    std::vector<std::pair<std::string, std::string>> states;
    std::vector<std::string> events; // since the last news, in order
};

struct DrawnObject {
    std::uint64_t id{};
    bool of_server = false; // of the server's mods at the player: their ids are their own
    // The Model's file: a path in the game's files ("ROUTES/…/SHAPES/x.s"),
    // or "@<mod id>/<path>" for one of a mod's own (then `files` are that
    // mod's: its folder, or the server's mod as the player downloaded it).
    std::string model;
    std::shared_ptr<const core::Vfs> files;
    Point position;                               // route metres (Vector's)
    std::array<float, 4> rotation{0, 0, 0, 1};    // a quaternion x, y, z, w, the scene's
    std::array<float, 3> scale{1, 1, 1};
    std::vector<DrawnNode> nodes; // its model's nodes posed by the mods
    std::array<float, 3> tint{1, 1, 1};     // render.MaterialParam "Colour"
    std::array<float, 3> emission{0, 0, 0}; // ... "Emission" (linear light)
    std::shared_ptr<const DrawnAnimation> animation; // null: as its model does by itself
};

// A mod's light at a player (render.Light, stage 6; ModHost::drawn_lights):
// a point light the game adds to the scene's lights each frame, its colour
// already times its intensity.
struct DrawnLight {
    std::uint64_t id{};
    Point position;                        // route metres
    std::array<float, 3> colour{1, 1, 1};  // linear-ish 0.., the shaders' diffuse
    float range = 10.0f;                   // m its light reaches
};

// The mods' component types without a game: the editor's "Add component"
// and inspector, scene files with mods' components (§3.8). Each mod's
// components/ files run in a state of their own (SERVER and CLIENT false,
// no world): their COMPONENT classes give the fields, labels and units.
class ComponentCatalog {
public:
    explicit ComponentCatalog(std::vector<ModSource> mods);
    ~ComponentCatalog();
    ComponentCatalog(const ComponentCatalog&) = delete;
    ComponentCatalog& operator=(const ComponentCatalog&) = delete;

    // Every class ("barrier/Barrier"), by name.
    [[nodiscard]] std::vector<const reflect::TypeInfo*> types() const;
    // A class's Label ("" none).
    [[nodiscard]] std::string label(const reflect::TypeInfo& type) const;
    // Adds every class to `registry`: scene files read and write them, a
    // component made by it has its fields' defaults. The registry must not
    // outlive the catalog.
    void register_types(scene::Registry& registry) const;
    // What did not load (a file's error, a field's spec), one line each.
    [[nodiscard]] const std::vector<std::string>& problems() const noexcept;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::mods
