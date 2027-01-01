// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The scene's own components besides the Transform (docs/scene.md; the
// editor's 2.1): a model, a light, a converted MSTS object's link. More come
// with their stages (Forest, Transfer, the MSTS kinds: the converter, 2.5).

#include <cstdint>
#include <string>

#include <openrts/scene/scene.hpp>

namespace openrts::scene {

struct Model;
struct Light;
struct MstsLink;
struct EditorState;
struct ModelLamp;
void describe(reflect::Type<EditorState>& type);
void describe(reflect::Type<ModelLamp>& type);
void describe(reflect::Type<Model>& type);
void describe(reflect::Type<Light>& type);
void describe(reflect::Type<MstsLink>& type);

// Any imported model (a .s, later a glTF): one representation of
// openRTS's own (docs/assets.md).
struct Model final : ComponentOf<Model> {
    AssetPath file;
};

enum class LightKind : std::uint8_t { cone, sphere };

// A lamp of its parent's model (docs/editor.md 3.1): the model's lamp
// `index` (its .sd's ESD_LightSources, or its .openrts's) as a child object,
// the Transform its place in the model (the lamp at its position, aimed
// along its +Z, `aim` metres to its PointsTo). Shared as a prefab's: an edit
// changes the model's lamp at every placement of the model. The editor makes
// these from the model when it reads a scene and never writes them into one
// (derived()); the model's lamps go to its .openrts.
struct ModelLamp final : ComponentOf<ModelLamp> {
    std::uint32_t index{};
    std::string name;       // ORTSName
    glm::vec3 colour{1.0f}; // its RGB
    float alpha = 1.0f;     // its A
    std::string flags;      // light_cone, light_sphere, night_auto, ...
    float aim = 1.0f;       // m: from the lamp to its PointsTo
    glm::vec2 radius{0.0f}; // m: the half sizes at PointsTo
    float distance = 0.0f;  // m: lit within this far of the camera (0: always)
    glm::vec3 attenuation{0.6f, 0.4f, 2.0f}; // as the .sd writes it: start share, length share, kind (2 linear)
    float spot_exponent = 0.0f;
    float source_radius = 0.0f;
    float auto_when_world_lit = 0.0f;
    float light_fade = 0.0f; // s
    std::uint32_t array_count = 0;
    glm::vec3 array_step{0.0f};
    float candela = 0.0f;
    float lumens = 0.0f;
    float kelvin = 0.0f;
    std::int32_t shadow_priority = 1;
};

// Made by the editor of something else (a model's lamp; a part of a
// prefab's copy, scene/prefab.hpp): left out of the scene's file and of
// copies.
[[nodiscard]] bool derived(const Object& object);

// A lamp: a cone along the object's +Z or a sphere, always lit; drawn as
// the renderer's scenery lamps (docs/inspector.md): its colour times the
// intensity, each channel at most 1, reaching `range`. A lamp of a lamp
// post: a child object of it (assets::placement_of).
struct Light final : ComponentOf<Light> {
    glm::vec3 colour{1.0f};
    float intensity = 1.0f;
    float range = 25.0f;      // m
    float half_angle = 30.0f; // degrees, a cone's
    LightKind kind = LightKind::cone;
};

// A converted MSTS object's place in the original (its .w's tile and UiD):
// the raw track database, .rtsdb and the junctions' animation refer to it.
struct MstsLink final : ComponentOf<MstsLink> {
    std::int32_t tile_x{};
    std::int32_t tile_z{};
    std::uint32_t uid{};
};

// The editor's own marks (docs/editor.md, 3.1): hidden (not drawn in the
// editor), locked (not chosen in the picture, not moved), a note. Never
// built into a route (strip_editor_only).
struct EditorState final : ComponentOf<EditorState> {
    bool hidden = false;
    bool locked = false;
    std::string note;
};

// Components only the editor reads: the build leaves them out.
[[nodiscard]] bool editor_only(const reflect::TypeInfo& type) noexcept;
// Takes them off every object (true: there were some).
bool strip_editor_only(Scene& scene);

// Transform, Model, Light, MstsLink, EditorState, Prefab (scene/prefab.hpp),
// Block (scene/block.hpp).
void register_scene_components(Registry& registry);

} // namespace openrts::scene
