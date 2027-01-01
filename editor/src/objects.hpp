// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's objects (docs/editor.md, 3.1): the live world's
// Hierarchy and Inspector windows, the choice in the Edit picture (a click,
// a box, by the GPU's ids), the gizmo (move, turn, scale; snapping, onto the
// ground or the track, Shift+drag copies), the commands (Ctrl+D, Delete,
// Ctrl+C/V, Ctrl+G, F2, hide, lock, F), a model dragged from the Assets
// window, and the MCP tools on objects. The host (host.cpp) runs it.

#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/ui/look.hpp>

#include <imgui.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::project {
struct Project;
}

namespace openrts::editor {

// What the host tells it each frame.
struct ObjectsFrame {
    const FrameState* frame = nullptr;
    const Bridge* bridge = nullptr;
    const project::Project* project = nullptr;
    Tab tab = Tab::edit;
    Tool tool = Tool::select;
    const Snapping* snap = nullptr;
};

// A component type's name as the Inspector shows it.
[[nodiscard]] std::string component_title(std::string_view name);

class TrackMove;

class ObjectsEditor {
public:
    ObjectsEditor();
    ~ObjectsEditor();
    ObjectsEditor(const ObjectsEditor&) = delete;
    ObjectsEditor& operator=(const ObjectsEditor&) = delete;

    // Before the windows: the live world on (the open project's built route
    // shown) or off, the ghost of a dropped model dropped when it left.
    void update(const ObjectsFrame& frame);
    // In the Edit panel right after its picture (its button the last item):
    // the gizmo, the clicks and the box, a model dropped from the Assets.
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered);
    // The Hierarchy and the Inspector (the viewer's own windows' places);
    // one that shows a car's instead (host.cpp) is left out.
    void draw_windows(bool tree = true, bool properties = true);
    // The keys (Ctrl+S, Ctrl+Z ...); `picture`: the Edit picture has the keys.
    // `deleted`: the Delete key over the picture is a tool's own (it did something).
    void shortcuts(bool picture, const std::function<bool()>& deleted = {});
    // The Create menu's lines: a figure, an empty object, a light.
    void create_menu();
    // F: the Edit camera to the chosen objects (true: done).
    bool focus() { return focus_on(world_.choice()); }
    // Esc: a gesture dropped, else the choice, else the prefab open closed
    // (true: it took the key).
    bool escape();
    // What a rectangle of the Edit picture shows (0..1) chosen; `then` with
    // the choice's keys (JSON) once the pick is read.
    void pick_and_choose(float x0, float y0, float x1, float y1, ChooseMode mode, bool box, std::function<void(const std::string&)> then);

    // Prefabs (docs/editor.md, stage 6; prefab_ui.cpp): the chosen objects
    // made one, its name asked for; one opened at a copy of it (at the
    // chosen one, or on the ground in the view, with none given).
    void ask_prefab();
    bool open_prefab(const std::string& path, const std::optional<ObjectKey>& copy, std::string& error);
    // The same asked for in the Assets window: why not, said over the picture.
    bool open_asked(const std::string& path);
    // Over the Edit picture while one is open: which, and the way out.
    void prefab_bar(ImVec2 pos, ImVec2 size);
    // A prefab as it is now, all of it in one picture (the Assets window's).
    [[nodiscard]] Thumbnail prefab_picture(const std::string& path);

    [[nodiscard]] bool active() const noexcept { return world_.active(); }
    [[nodiscard]] World& world() noexcept { return world_; }
    // All in the scenes of the chosen; with nothing chosen all of the open
    // prefab, else of the tile the camera is over.
    void choose_all();
    // For the status bar: what is chosen, the unsaved scenes, or why the
    // objects cannot be edited ("" none of these).
    [[nodiscard]] std::string status() const;
    // Why the live world is off (a project open), "" when it is on.
    [[nodiscard]] std::string why_off() const;
    [[nodiscard]] bool has_mouse() const noexcept { return has_mouse_; }
    [[nodiscard]] std::vector<ObjectMark> marks();
    // Ctrl+S: the changed scenes written; `then` (the host's build) after.
    bool save(std::string& error);
    // A signal's own rows over its component's fields (the host's: its letter, its purpose in the signalling).
    void set_signal_ui(std::function<void(const ObjectKey&)> draw) { signal_ui_ = std::move(draw); }
    // A drawn track's own rows over its component's fields (track_parts.hpp), one or several chosen.
    void set_track_ui(std::function<void()> draw) { track_ui_ = std::move(draw); }
    // The track scene's objects under the gizmo (track_move.hpp).
    void set_track_move(TrackMove* move) noexcept { track_move_ = move; }
    // The figures' part of it (the host's: block_tools.hpp): their fields in
    // place of the component's own (the edit's name for the undo, "" none);
    // their menu, true when one was taken; a click on one chosen already,
    // where in the picture (0..1); whether the Scale tool's handles are theirs.
    struct Figures {
        std::function<std::string(std::span<const ObjectKey> keys, bool read_only)> fields;
        std::function<bool()> menu;
        std::function<void(const ObjectKey& key, float x, float y)> clicked_again;
        std::function<bool()> has_handles;
    };
    void set_figures(Figures figures) { figures_ = std::move(figures); }
    void set_saved_callback(std::function<void()> then) { saved_ = std::move(then); }
    // Saved with the scenes (the ground's tiles, 3.3), and how many of it
    // are not saved.
    void set_also_save(std::function<bool(std::string&)> save, std::function<std::size_t()> unsaved) {
        also_save_ = std::move(save);
        also_unsaved_ = std::move(unsaved);
    }

    // Is the signalling's file, saved with them too, changed?
    void set_signalling_unsaved(std::function<bool()> unsaved) { signalling_unsaved_ = std::move(unsaved); }

    // The MCP tools on the objects (docs/editor.md, "MCP").
    void add_tools(mcp::Endpoint& endpoint);
    // For the tools of others on them: a key as MCP gives and takes it; a
    // call that changes them, one step of the undo ("MCP: ...").
    [[nodiscard]] core::json5::Value key_value(const ObjectKey& key) const;
    [[nodiscard]] std::optional<ObjectKey> key_of(const core::json5::Value& args);
    [[nodiscard]] mcp::ToolResult in_step(const std::function<mcp::ToolResult()>& work);
    // Fields of the chosen objects in another window than the Inspector
    // (block_edit.cpp): what the step they began is ("" nothing changed);
    // it ends once no field is held.
    void name_step(std::string step) {
        if (!step.empty()) edited_ = std::move(step);
    }
    void end_fields();

private:
    struct Gesture;
    ObjectsFrame frame_;
    World world_;
    bool lamps_wired_ = false;
    bool tree_shown_ = true; // the Hierarchy is the map's (draw_windows)
    std::string why_;                  // why it is not active
    const void* tried_content_ = nullptr; // attach tried with this route
    std::string tried_project_;
    bool has_mouse_ = false;
    std::function<void()> saved_;
    std::function<void(const ObjectKey&)> signal_ui_;
    std::function<void()> track_ui_;
    TrackMove* track_move_ = nullptr;
    Figures figures_;
    std::string edited_; // the fields' step's name, by who drew them ("": the usual one)
    std::function<bool(std::string&)> also_save_;
    std::function<std::size_t()> also_unsaved_;
    std::function<bool()> signalling_unsaved_;

    // The Hierarchy.
    char filter_[128]{};
    std::optional<ObjectKey> rename_;  // F2: its name being typed
    char rename_text_[256]{};
    bool rename_focus_ = false;
    std::optional<ObjectKey> scroll_to_;
    std::vector<scene::ObjectId> scroll_way_; // those it is under: opened
    std::uint64_t seen_revision_ = 0;
    // What a menu or a button of the two windows asked for: once they are
    // drawn (a step may delete what is being drawn).
    std::function<void()> after_windows_;

    // Prefabs: the name asked for; what the last command could not do, said
    // at the copy it was for.
    bool prefab_asked_ = false;
    char prefab_name_[128]{};
    std::vector<ObjectKey> prefab_from_; // what it is made of
    ThumbnailScene prefab_preview_;      // the same for the dialog's picture
    std::string prefab_preview_name_;
    int prefab_previews_ = 0;
    std::string prefab_error_;
    ObjectKey prefab_error_at_;
    std::map<std::string, std::string> prefab_pictures_; // each one's picture made last (Bridge::scene_thumbnail's name)
    double prefab_reading_ = 0.0; // ms this frame spent reading prefabs for them

    // The Edit picture.
    std::optional<ImVec2> press_;  // the left button went down here (no gizmo, no Alt)
    bool boxing_ = false;
    int pick_serial_ = 0;
    // The gizmo's drag: each object's matrix at its start (scene space).
    std::unique_ptr<Gesture> gesture_;
    bool gizmo_cancelled_ = false; // Esc: ignored till the button is let go
    bool gizmo_over_ = false;      // the pointer is over its handles, or drags one
    // A model or a prefab dragged from the Assets window: the object made
    // for it.
    std::optional<ObjectKey> ghost_;
    std::string ghost_file_;
    int ghost_frame_ = -1;

    [[nodiscard]] std::vector<ObjectKey> movable() ;
    [[nodiscard]] std::optional<glm::mat4> scene_matrix(const ObjectKey& key);
    [[nodiscard]] std::optional<glm::mat4> gizmo_place(const ObjectKey& key);
    [[nodiscard]] std::optional<RoutePose> pose_from_scene(const glm::mat4& m) const;
    [[nodiscard]] glm::vec3 to_scene(const RoutePose& pose) const;
    [[nodiscard]] std::optional<RoutePose> under_cursor() const;
    [[nodiscard]] std::optional<RoutePose> view_centre() const;
    // The tile the Edit camera is over.
    [[nodiscard]] std::pair<std::int32_t, std::int32_t> camera_tile() const;
    bool focus_on(std::span<const ObjectKey> keys);
    // `picture`: the item its picture is.
    void draw_gizmo(ImVec2 pos, ImVec2 size, ImGuiID picture);
    void choose_picked(const PickResult& result, ChooseMode mode, bool box);
    void tree_node(const SceneKey& scene, scene::Object& object, const std::string& filter);
    void object_menu(const SceneKey& scene, scene::Object* object);
    void create_items(const SceneKey& scene, const std::optional<ObjectKey>& parent);
    void inspector();
    void copy_choice();
    void paste(bool at_cursor);
    void begin_rename(const ObjectKey& key);
    [[nodiscard]] std::string tile_label(const SceneKey& key) const;
    // The prefab an object is a copy of, or a part of, and that copy.
    [[nodiscard]] std::optional<std::pair<std::string, ObjectKey>> prefab_of(const ObjectKey& key);
    // What a click on it chooses: a copy whole, then (chosen, and not
    // `whole`) the part itself; with a prefab open only its objects.
    [[nodiscard]] std::optional<ObjectKey> picked(const ObjectKey& key, bool whole);
    // In its line of the Hierarchy.
    [[nodiscard]] std::string prefab_note(const ObjectKey& key, const scene::Object& object, ui::look::Tone& tone);
    void open_here(const std::string& path, const ObjectKey& copy);
    // Its copy nearest to a place, no farther than `within` metres.
    [[nodiscard]] std::optional<ObjectKey> copy_near(const std::string& path, const RoutePose& place, double within);
    void prefab_dialog();
    // The objects and what is under them, as they stand, for one picture.
    [[nodiscard]] ThumbnailScene picture_of(std::span<const ObjectKey> keys);
    // The Inspector's part for copies and their parts.
    void prefab_block(const std::vector<ObjectKey>& keys);
    // The MCP tool on them (`step`: each call one step of the undo).
    void add_prefab_tool(mcp::Endpoint& endpoint, std::function<mcp::ToolResult(const std::function<mcp::ToolResult()>& work)> step);
};

} // namespace openrts::editor
