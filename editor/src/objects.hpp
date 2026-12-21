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

#include <imgui.h>

#include <glm/glm.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <thread>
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
    // The Hierarchy and the Inspector (the viewer's own windows' places).
    void draw_windows();
    // The keys (Ctrl+S, Ctrl+Z ...); `picture`: the Edit picture has the keys.
    void shortcuts(bool picture);
    // F: the Edit camera to the chosen objects (true: done).
    bool focus();
    // Esc: a gesture dropped, else the choice (true: it took the key).
    bool escape();
    // What a rectangle of the Edit picture shows (0..1) chosen; `then` with
    // the choice's keys (JSON) once the pick is read.
    void pick_and_choose(float x0, float y0, float x1, float y1, ChooseMode mode, bool box, std::function<void(const std::string&)> then);

    [[nodiscard]] bool active() const noexcept { return world_.active(); }
    [[nodiscard]] World& world() noexcept { return world_; }
    // For the status bar: what is chosen, the unsaved scenes, or why the
    // objects cannot be edited ("" none of these).
    [[nodiscard]] std::string status() const;
    // Why the live world is off (a project open), "" when it is on.
    [[nodiscard]] std::string why_off() const;
    [[nodiscard]] bool has_mouse() const noexcept { return has_mouse_; }
    [[nodiscard]] std::vector<ObjectMark> marks();
    // Ctrl+S: the changed scenes written; `then` (the host's build) after.
    bool save(std::string& error);
    void set_saved_callback(std::function<void()> then) { saved_ = std::move(then); }
    // Saved with the scenes (the ground's tiles, 3.3), and how many of it
    // are not saved.
    void set_also_save(std::function<bool(std::string&)> save, std::function<std::size_t()> unsaved) {
        also_save_ = std::move(save);
        also_unsaved_ = std::move(unsaved);
    }

    // The MCP tools on the objects (docs/editor.md, "MCP").
    void add_tools(mcp::Endpoint& endpoint);

private:
    struct Gesture;
    ObjectsFrame frame_;
    World world_;
    bool lamps_wired_ = false;
    // asset_used_by on a texture: the models read in the background.
    std::atomic<bool> texture_search_{false};
    std::thread texture_worker_;
    std::string why_;                  // why it is not active
    const void* tried_content_ = nullptr; // attach tried with this route
    std::string tried_project_;
    bool has_mouse_ = false;
    std::function<void()> saved_;
    std::function<bool(std::string&)> also_save_;
    std::function<std::size_t()> also_unsaved_;

    // The Hierarchy.
    char filter_[128]{};
    std::optional<ObjectKey> rename_;  // F2: its name being typed
    char rename_text_[256]{};
    bool rename_focus_ = false;
    std::optional<ObjectKey> scroll_to_;
    std::uint64_t seen_revision_ = 0;

    // The Edit picture.
    std::optional<ImVec2> press_;  // the left button went down here (no gizmo, no Alt)
    bool boxing_ = false;
    int pick_serial_ = 0;
    // The gizmo's drag: each object's matrix at its start (scene space).
    std::unique_ptr<Gesture> gesture_;
    bool gizmo_cancelled_ = false; // Esc: ignored till the button is let go
    // A model dragged from the Assets window: the object made for it.
    std::optional<ObjectKey> ghost_;
    std::string ghost_file_;
    int ghost_frame_ = -1;

    [[nodiscard]] std::vector<ObjectKey> movable() ;
    [[nodiscard]] std::optional<glm::mat4> scene_matrix(const ObjectKey& key);
    [[nodiscard]] std::optional<RoutePose> pose_from_scene(const glm::mat4& m) const;
    [[nodiscard]] glm::vec3 to_scene(const RoutePose& pose) const;
    [[nodiscard]] std::optional<RoutePose> under_cursor() const;
    [[nodiscard]] std::optional<RoutePose> view_centre() const;
    void draw_gizmo(ImVec2 pos, ImVec2 size);
    void choose_picked(const PickResult& result, ChooseMode mode, bool box);
    void tree_node(const SceneKey& scene, scene::Object& object, const std::string& filter);
    void object_menu(const SceneKey& scene, scene::Object* object);
    void inspector();
    void copy_choice();
    void paste(bool at_cursor);
    void begin_rename(const ObjectKey& key);
};

} // namespace openrts::editor
