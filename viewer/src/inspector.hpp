// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The inspector (F12): a tree of what is on the map around the camera (the
// world's objects by tile, the trains by car) and the chosen one's
// properties in a window of its own: where it is, its shape and the file it
// comes from, its materials. A material drawn FullBright can be lit as an
// ordinary one; that goes into a mod as the shape's `<shape>.openrts`
// (formats/shape_override.hpp), the shape itself left as it is.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <tuple>
#include <string>
#include <utility>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <openrts/core/vfs.hpp>
#include <openrts/editor/unsaved.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/material.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/formats/shape_override.hpp>
#include <openrts/renderer/route_streamer.hpp>
#include <openrts/renderer/wide_lines.hpp>

namespace openrts::renderer {
class ModelLibrary;
}

namespace openrts::editor {
class UndoStack;
}

namespace openrts::viewer {

class TrainView;

// What the scene shows the inspector, each frame.
struct InspectorWorld {
    const std::vector<renderer::StreamedInstance>* instances = nullptr;
    renderer::ModelLibrary* library = nullptr;
    const core::Vfs* vfs = nullptr;
    formats::RoutePosition origin{};
    TrainView* trains = nullptr;
    std::filesystem::path root; // the installation (MODS_OPENRTS, openrts.ini)
    // The tile the camera is in: marked in the tree (2026-12-05).
    std::optional<std::pair<std::int32_t, std::int32_t>> camera_tile;
};

// The lamp's ImGuizmo gizmo has the mouse (over it or held), drawn this
// frame or the last: the camera leaves the mouse to it.
[[nodiscard]] bool lamp_gizmo_wants_mouse();
// The mouse in the gizmo's square (its window): the left button is the
// gizmo's there, the others still the camera's.
[[nodiscard]] bool lamp_gizmo_square_hovered();

class Inspector {
public:
    Inspector();

    void toggle() noexcept { open_ = !open_; }
    void set_open(const bool open) noexcept { open_ = open; }
    [[nodiscard]] bool open() const noexcept { return open_; }
    // Clicks in the scene choose an object instead of working it.
    [[nodiscard]] bool picking() const noexcept { return open_ && (editor_ ? editor_picks_ : picking_); }
    // The map editor (docs/editor.md, stage 1): the two windows docked as
    // its Hierarchy and Inspector, always open; a click in the world
    // chooses in its Edit tab (the Select tool), works the game in its Play
    // tab. `edit_tab`: its marks (the chosen object's box, the lamps, the
    // gizmo) drawn, none in the Play tab. The chosen lamp's gizmo is the
    // Edit bar's tool: `gizmo` 1 its Move (arrows), 0 its Rotate (rings),
    // -1 none (the other tools); `world_axes` its World/Local.
    void set_editor(const bool docked, const bool edit_tab, const bool clicks_choose, const int gizmo, const bool world_axes) noexcept {
        editor_ = docked;
        editor_edit_ = edit_tab;
        editor_picks_ = clicks_choose;
        editor_gizmo_ = gizmo;
        if (!docked) return;
        open_ = true;
        if (gizmo >= 0) gizmo_operation_ = gizmo;
        gizmo_space_ = world_axes ? 1 : 0;
    }
    // The map editor's live world (docs/editor.md 3.1): its Hierarchy and
    // Inspector are the editor's own; this one's properties (the lamps, the
    // materials) show as its Model window, of the editor's active object
    // (a world object's tile and UiD; none: nothing), its tree not drawn.
    // The map editor's undo stack (none: the lamps' own undo).
    void set_shared_undo(editor::UndoStack* undo) noexcept { shared_undo_ = undo; }
    void set_objects_mode(const bool on, const std::optional<std::tuple<std::int32_t, std::int32_t, std::uint32_t>>& active) noexcept {
        objects_mode_ = on;
        if (!on) return;
        if (!active) {
            selection_ = {};
            return;
        }
        const auto [x, z, uid] = *active;
        if (selection_.kind != Selection::Kind::world || selection_.tile_x != x || selection_.tile_z != z || selection_.uid != uid) {
            selection_ = {.kind = Selection::Kind::world, .tile_x = x, .tile_z = z, .uid = uid};
            lamp_ = 0;
        }
    }
    [[nodiscard]] bool objects_mode() const noexcept { return objects_mode_; }
    // The editor draws a car in the Hierarchy's or the Inspector's place
    // (docs/car-editor.md): this one's are left out of it.
    void set_claimed(const bool tree, const bool properties) noexcept { tree_claimed_ = tree, properties_claimed_ = properties; }
    // The chosen object's name ("" when nothing is chosen).
    [[nodiscard]] std::string chosen_name(const InspectorWorld& world) const;
    // The editor's F: the camera to the chosen object, as a double click
    // in the tree does.
    void fly_to_chosen(const InspectorWorld& world) { fly_to(world); }
    // The editor's Esc: nothing chosen.
    void deselect() noexcept { selection_ = {}; }
    // A click in the scene: the nearest object (world or train car) the ray
    // from `eye` along `direction` meets, by its shape's box.
    void pick(const glm::vec3& eye, const glm::vec3& direction, const InspectorWorld& world);
    // The car of `train` the ray meets, and how far along the ray: the
    // nearest thing it meets, or (`through`) the first of the train's cars
    // by its box whatever stands before it.
    [[nodiscard]] std::optional<std::pair<std::size_t, float>> pick_car(const glm::vec3& eye, const glm::vec3& direction, const InspectorWorld& world,
                                                                        std::uint64_t train, bool through) const;
    // The two windows (ImGui).
    void draw(const InspectorWorld& world);
    // The chosen object's box, for the scene's helper lines.
    void add_selection_lines(const InspectorWorld& world, std::vector<renderer::WideLine>& lines) const;
    // The choice as text: open or not, what is chosen, its shape and
    // primitive states (--capture-inspect).
    [[nodiscard]] std::string report(const InspectorWorld& world) const;
    // A shape whose materials were changed here and not saved: its file ("":
    // none); all of them saved to the mod, as their buttons do ("" done, else
    // why not).
    [[nodiscard]] std::string unsaved_model() const;
    std::string save_models(const InspectorWorld& world);
    // The same, each shape's file as it would be written, for the editor's
    // autosave; one put back, not saved (false: newer changes of that shape
    // are here, or it does not read).
    [[nodiscard]] std::vector<editor::ModelEdit> edits(const InspectorWorld& world) const;
    bool put_back(const InspectorWorld& world, const editor::ModelEdit& edit);
    // The world object's lamp the lamps' editor holds on (to set it by day,
    // paused too): its tile, UiD and lamp.
    struct HeldLamp {
        std::int32_t tile_x{}, tile_z{};
        std::uint32_t uid{};
        std::size_t index{};
    };
    [[nodiscard]] std::optional<HeldLamp> held_lamp() const;
    // The lamps' gizmo in the world (inspector_lamps.cpp): a click on a
    // lamp's marker chooses it, on a handle of the chosen one starts
    // dragging it (true: the click was the gizmo's); while the button is
    // held the drag follows the ray; let go, it ends. `hover`: the handle
    // under the mouse, drawn brighter.
    bool begin_drag(const glm::vec3& eye, const glm::vec3& direction, const InspectorWorld& world);
    void drag(const glm::vec3& eye, const glm::vec3& direction, const InspectorWorld& world);
    void end_drag() noexcept { drag_.reset(); }
    [[nodiscard]] bool dragging() const noexcept { return drag_.has_value(); }
    void hover(const std::optional<glm::vec3>& eye, const std::optional<glm::vec3>& direction);
    // The camera as last drawn, for the lamp's ImGuizmo gizmo (rings to turn
    // it, arrows to move it), drawn by draw(); while the mouse is over it or
    // it is held, the scene's clicks are its (gizmo_wants_mouse).
    void set_camera(const glm::mat4& view, float vertical_fov, float aspect) noexcept {
        camera_view_ = view;
        camera_fov_ = vertical_fov;
        camera_aspect_ = aspect;
    }
    [[nodiscard]] bool gizmo_wants_mouse() const noexcept { return gizmo_over_ || gizmo_using_; }
    // "Go to": where the camera goes and what it looks at, taken once.
    [[nodiscard]] std::optional<std::pair<glm::vec3, glm::vec3>> take_fly_to() { return std::exchange(fly_to_, std::nullopt); }

private:
    struct Selection {
        enum class Kind : std::uint8_t { none, world, car } kind = Kind::none;
        // World: the object's tile and UiD (unique in its tile).
        std::int32_t tile_x{}, tile_z{};
        std::uint32_t uid{};
        // Car: its train and place in it.
        std::uint64_t train{};
        std::size_t car{};
    };
    // What the ray meets first and how far along it.
    [[nodiscard]] std::optional<std::pair<float, Selection>> nearest(const glm::vec3& eye, const glm::vec3& direction, const InspectorWorld& world) const;
    // The chosen object as it is now: its shape, its transform, a name.
    struct Resolved {
        core::VirtualPath shape;
        glm::mat4 transform{1.0f};
        std::string name;
        const renderer::StreamedInstance* instance = nullptr;
    };

    [[nodiscard]] std::optional<Resolved> resolve(const InspectorWorld& world) const;
    void select(const Selection& selection) noexcept;
    void draw_tree(const InspectorWorld& world);
    void draw_properties(const InspectorWorld& world);
    void draw_materials(const InspectorWorld& world, const core::VirtualPath& shape);
    // openRTS's material of a part (PBR stage 4): as drawn, where each field
    // came from, the inspector's numbers (the shape's material file).
    void draw_pbr_material(const InspectorWorld& world, const core::VirtualPath& shape);
    formats::ShapeMaterialFile& material_file(const InspectorWorld& world, const core::VirtualPath& shape);
    void apply_material(const InspectorWorld& world, const core::VirtualPath& shape);
    void save_material(const InspectorWorld& world, const core::VirtualPath& shape);
    void fly_to(const InspectorWorld& world);
    // The shape's override being edited: read once when a shape is chosen.
    formats::ShapeOverride& edited(const InspectorWorld& world, const core::VirtualPath& shape);
    void apply_edit(const InspectorWorld& world, const core::VirtualPath& shape);
    void save_edit(const InspectorWorld& world, const core::VirtualPath& shape);
    // The same beside the shape in its route's folder (a route's own shape):
    // it goes with the route to everyone who has it.
    void save_edit_to_route(const InspectorWorld& world, const core::VirtualPath& shape);
    // The lamps into the shape's own .sd (its ESD_LightSources), a folder's,
    // the first time kept as .sd.bak; the override's lamps then dropped.
    void save_lamps_to_sd(const InspectorWorld& world, const core::VirtualPath& shape);
    // The lamps (inspector_lamps.cpp): a car's lights, a shape's lamps.
    [[nodiscard]] std::string lamp_key() const;
    void draw_lamps(const InspectorWorld& world, const core::VirtualPath& shape);
    void draw_car_lamps(const InspectorWorld& world);
    void draw_shape_lamps(const InspectorWorld& world, const core::VirtualPath& shape);
    void add_lamp_lines(const InspectorWorld& world, const core::VirtualPath& shape, const glm::mat4& transform,
                        std::vector<renderer::WideLine>& lines) const;

    bool open_ = false;
    bool picking_ = true;
    bool editor_ = false;       // docked in the map editor
    bool editor_picks_ = false; // its Edit tab: a click chooses
    bool objects_mode_ = false; // the editor's live world: only the Model window
    bool tree_claimed_ = false, properties_claimed_ = false; // set_claimed
    bool editor_edit_ = false;  // its Edit tab shown
    int editor_gizmo_ = -1;     // the lamp gizmo its tool asks (1 move, 0 turn, -1 none)
    char filter_[96]{};
    char mod_[64]{};
    Selection selection_;
    bool scroll_to_selection_ = false;
    std::optional<std::pair<glm::vec3, glm::vec3>> fly_to_;
    // The override being edited, of `edited_shape_`; `dirty_`: not saved.
    std::string edited_shape_;
    std::optional<core::VirtualPath> edited_path_;
    formats::ShapeOverride edited_;
    bool dirty_ = false;
    bool look_dirty_ = false; // its materials' part of it (the lamps' is lamp_dirty_)
    std::string status_;
    // The shape's material entries being edited (PBR stage 4), of
    // `material_shape_`; the part chosen; `material_dirty_`: not saved.
    std::string material_shape_;
    std::optional<core::VirtualPath> material_path_;
    formats::ShapeMaterialFile material_;
    std::uint32_t material_part_ = 0;
    bool material_dirty_ = false;
    std::string material_status_;
    // Changed and not saved when another shape was chosen: theirs again once
    // they are, asked about with the rest when the editor closes.
    std::vector<std::pair<core::VirtualPath, formats::ShapeOverride>> looks_left_;
    std::vector<std::pair<core::VirtualPath, formats::ShapeMaterialFile>> materials_left_;
    // The lamps' editor: the chosen lamp and State, of the selection
    // `lamp_of_`; held on; `lamp_dirty_`: not saved.
    std::string lamp_of_;
    int lamp_ = 0, lamp_state_ = 0;
    bool lamp_hold_ = true;
    bool lamp_dirty_ = false;
    std::string lamp_status_;
    // The gizmo's handles as last drawn (add_lamp_lines): a lamp's marker
    // (choose it), the chosen one's arrows (move along the shape's x, y, z),
    // its middle (move in the view's plane), its beam's end (aim it), its
    // cone's rim (open or close it; a sphere's or a glow's size).
    struct Handle {
        enum class Kind : std::uint8_t { lamp, axis, free, aim, rim, source } kind = Kind::lamp;
        glm::vec3 at{};
        int axis = 0;        // Kind::axis: 0 x, 1 y, 2 z
        std::size_t lamp{};  // Kind::lamp
    };
    mutable std::vector<Handle> handles_;
    int hovered_ = -1;
    glm::vec3 eye_{};
    // The chosen lamp as drawn: `frame` its numbers' space to the scene
    // (a car's shape, turned for a light of the last car; a shape's), where
    // it is and the way it shines in the scene, its cone (tangents of its
    // half angles) or its size (a sphere, a glow), how far it is drawn.
    struct LampGeometry {
        glm::mat4 frame{1.0f};
        glm::mat4 place{1.0f};
        glm::vec3 at{}, beam{0.0f, 0.0f, 1.0f};
        bool cone = false;
        float tangent_x{}, tangent_y{}, reach{}, size{};
        float source{}; // its source's radius: the cone starts as a disc of it
    };
    [[nodiscard]] std::optional<LampGeometry> lamp_geometry(const InspectorWorld& world, const core::VirtualPath& shape,
                                                            const glm::mat4& transform) const;
    struct Drag {
        Handle handle;
        glm::vec3 start{};      // where the ray met it
        glm::vec3 view{};       // the ray at the start: the drag plane's normal
        glm::mat4 frame{1.0f};  // the lamp's numbers' space to the scene
        glm::vec3 lamp_at{};    // the lamp, the scene
        glm::vec3 beam{};       // its way, the scene (unit)
        float tangent{};        // its cone's at the start
        float size{};           // its size at the start (a sphere, a glow)
        float source{};         // its source's radius, the scene's m (the cone's start)
        float along{};          // Kind::axis: where on its axis the ray met it
        std::vector<formats::LightDefinition> car;  // as it was (a car)
        std::vector<formats::ShapeLight> shape;     // as it was (a shape)
    };
    std::optional<Drag> drag_;
    // The ImGuizmo gizmo (inspector_lamps.cpp, draw_lamp_gizmo): the camera,
    // what it does (0 turn, 1 move), the lamp's place it holds while used.
    glm::mat4 camera_view_{1.0f};
    float camera_fov_ = 1.0f, camera_aspect_ = 1.0f;
    int gizmo_operation_ = 0;
    int gizmo_space_ = 0; // 0 the lamp's own axes (Local), 1 the world's (World)
    bool gizmo_over_ = false, gizmo_using_ = false;
    glm::mat4 gizmo_place_{1.0f};
    // The chosen shape lamp's rotation as Unity shows it (X, Y, Z degrees;
    // Ry Rx Rz, its beam the rotated +z), kept by the editor: the format has
    // only the point it shines to, so Z (the roll) is the editor's alone,
    // and the angles stay as set where the beam alone cannot tell them (a
    // yaw with the beam straight down). Taken again from the beam when it
    // changed some other way.
    glm::vec3 lamp_euler_{0.0f};
    std::string lamp_euler_key_;
    glm::vec3& lamp_euler_for(const glm::vec3& beam);
    void draw_lamp_gizmo(const InspectorWorld& world);
    bool start_drag(const Handle& handle, const glm::vec3& eye, const glm::vec3& direction, const InspectorWorld& world);
    void apply_drag(const InspectorWorld& world, std::optional<glm::vec3> moved, std::optional<glm::vec3> way, std::optional<float> tangent,
                    std::optional<float> size, std::optional<float> source);
    void apply_shape_lamps(const InspectorWorld& world, const core::VirtualPath& shape, std::vector<formats::ShapeLight> lamps);
    // The lamps' undo and redo: the lamps as they were before each change
    // (a field dragged, a lamp added or taken out, a handle dragged, back to
    // the files), of the selection `key`; a drag one step.
    struct LampSnapshot {
        std::string key;
        bool car = false;
        std::vector<formats::LightDefinition> car_lights;
        std::vector<formats::ShapeLight> shape_lamps;
        int lamp = 0, state = 0;
        // Whose: the shape, or the car (its train and place).
        core::VirtualPath shape;
        std::uint64_t car_train{};
        std::size_t car_index{};
    };
    std::vector<LampSnapshot> lamp_undo_, lamp_redo_;
    core::VirtualPath lamp_shape_; // the lamps' shape the panel shows
    // The map editor's undo (docs/editor.md 3.1): with a project open, the
    // lamps' steps go on its stack (Ctrl+Z there undoes either); a step's
    // undo or redo is asked for there and done here at the next frame, with
    // the world (apply_lamp_requests).
    editor::UndoStack* shared_undo_ = nullptr;
    struct LampStep {
        LampSnapshot before;
        std::optional<LampSnapshot> after; // taken when it is undone
    };
    struct LampRequest {
        std::shared_ptr<LampStep> step;
        bool redo = false;
    };
    std::shared_ptr<std::vector<LampRequest>> lamp_requests_ = std::make_shared<std::vector<LampRequest>>();
    void apply_lamp_requests(const InspectorWorld& world);
    [[nodiscard]] std::optional<LampSnapshot> snapshot_like(const InspectorWorld& world, const LampSnapshot& like) const;
    void restore_lamps(const InspectorWorld& world, const LampSnapshot& snapshot);
    bool lamp_editing_ = false; // a field still held: its change goes on in the same step
    [[nodiscard]] std::optional<LampSnapshot> lamp_snapshot(const InspectorWorld& world, const core::VirtualPath& shape) const;
    void remember_lamps(LampSnapshot before, bool continuing);
    void step_lamps(const InspectorWorld& world, const core::VirtualPath& shape, bool redo);
};

} // namespace openrts::viewer
