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
void describe(reflect::Type<EditorState>& type);
void describe(reflect::Type<Model>& type);
void describe(reflect::Type<Light>& type);
void describe(reflect::Type<MstsLink>& type);

// Any imported model (a .s, later a glTF): one representation of
// openRTS's own (docs/assets.md).
struct Model final : ComponentOf<Model> {
    AssetPath file;
};

enum class LightKind : std::uint8_t { cone, sphere };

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

// Transform, Model, Light, MstsLink, EditorState.
void register_scene_components(Registry& registry);

} // namespace openrts::scene
