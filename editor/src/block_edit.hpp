// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's Block tool (docs/editor.md, "Blocks"): blocks drawn over a
// grid - the base, then the height - and changed by their faces, edges and
// corners, cut by a plane, pulled out of one another, made hollow, saved as a
// model. A block is a figure like any other (scene/block.hpp,
// block_tools.hpp): only the ways to make and change one are here.

#include <openrts/core/json5.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/scene/block.hpp>

#include "block_tools.hpp"
#include "import_files.hpp"
#include "picture_view.hpp"

#include <imgui.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

namespace openrts::editor {

class MaterialWindow;
class ObjectsEditor;
class ProjectWork;

enum class BlockMode : std::uint8_t { draw, faces, edges, corners, cut };
enum class CutKeep : std::uint8_t { both, first, second };
inline constexpr std::array block_grids{0.1, 0.25, 0.5, 1.0}; // m

class BlockEdit {
public:
    BlockEdit(ObjectsEditor& objects, BlockTools& blocks, MaterialWindow& materials);
    ~BlockEdit();
    BlockEdit(const BlockEdit&) = delete;
    BlockEdit& operator=(const BlockEdit&) = delete;

    void update(const BlockFrame& frame, ProjectWork* work);
    // In the Edit panel, after the figures'. `picture`: its button's id.
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered, ImGuiID picture);
    void draw_window();
    void open_window() noexcept { window_open_ = true; }
    // The keys while the tool is in the hand: the grid's step.
    void shortcuts(bool picture);
    bool escape();
    [[nodiscard]] bool has_mouse() const noexcept { return has_mouse_; }
    // What the mouse does now, or why it could not (over the picture).
    [[nodiscard]] std::string tool_line() const;

    void set_mode(BlockMode mode);
    void set_mode(std::string_view id); // "draw", "faces", "edges", "corners", "cut"
    [[nodiscard]] BlockMode mode() const noexcept { return mode_; }
    void set_grid(double step);
    [[nodiscard]] double grid() const noexcept { return grid_; }
    void add_tools(mcp::Endpoint& endpoint);
    [[nodiscard]] core::json5::Value settings_json() const;
    void load_settings(const core::json5::Value& value);

    // Whole steps of the undo: "" done, else why it was not. `made`: the
    // blocks there are now for it.
    std::string move_face(const ObjectKey& key, std::size_t face, double by);
    std::string move_corners(const ObjectKey& key, std::span<const glm::dvec3> points);
    std::string make_flat(const ObjectKey& key);
    std::string cut(const ObjectKey& key, const glm::dvec3& normal, double distance, CutKeep keep, std::vector<ObjectKey>& made);
    std::string extrude(const ObjectKey& key, std::size_t face, double height, std::vector<ObjectKey>& made);
    std::string make_hollow(const ObjectKey& key, double thickness, std::span<const std::size_t> open, std::vector<ObjectKey>& made);
    // The blocks a model of the project (Models/<name>.glb): the file at once,
    // an object of it in their place when the route has it.
    std::string save_model(std::span<const ObjectKey> keys, const std::string& name, std::string& file);

private:
    struct Plane;
    struct Draft;
    struct Pull;
    struct Shift;
    struct Cut;
    struct Waiting { // a model saved: put where its blocks are once it is built
        std::string source;
        RoutePose at;
        std::vector<ObjectKey> blocks;
        std::chrono::steady_clock::time_point until;
    };

    [[nodiscard]] World& world() const;
    // The only one chosen, when it is a block that may be changed.
    [[nodiscard]] std::optional<ObjectKey> chosen() const;
    // Every block among the chosen objects and under them.
    [[nodiscard]] std::vector<ObjectKey> chosen_blocks() const;
    [[nodiscard]] bool may_change(const ObjectKey& key) const;
    // Metres: the grid's, or a centimetre with Ctrl.
    [[nodiscard]] double step() const;

    [[nodiscard]] std::optional<Plane> plane_at(const BlockTools::Surface& on) const;
    void draw_grid(ImDrawList* list, const Plane& plane, const glm::dvec3& at) const;
    void draw_box(ImDrawList* list, const Plane& plane, const glm::dvec3& low, const glm::dvec3& high) const;
    void edges_of(ImDrawList* list, const scene::BlockGeometry& geometry, const glm::dmat4& at, ImU32 colour, float width) const;
    void size_label(ImDrawList* list, const glm::dvec3& at, double metres) const;

    void draw_mode(ImDrawList* list, bool hovered);
    void face_mode(ImDrawList* list, bool hovered);
    void point_mode(ImDrawList* list, ImVec2 pos, ImVec2 size, bool hovered, ImGuiID picture);
    void cut_mode(ImDrawList* list, bool hovered);
    void finish_draft();
    void drop();

    // In the open step: the block made this, its place kept.
    void set_shape(const ObjectKey& key, scene::BlockShape shape);
    // More blocks of the same object's place, looks and flags beside it.
    std::vector<ObjectKey> put_beside(const ObjectKey& key, std::span<const scene::BlockShape> shapes);
    // Its origin in the middle of its bottom again, when nothing is under it:
    // how far that went (the block's metres).
    glm::dvec3 settle(const ObjectKey& key);
    void refuse(scene::BlockRefusal why);
    void place_saved();

    void block_ui(const ObjectKey& key);
    void model_ui(std::span<const ObjectKey> blocks);

    ObjectsEditor& objects_;
    BlockTools& blocks_;
    MaterialWindow& materials_;
    ProjectWork* work_ = nullptr;
    BlockFrame frame_;
    PictureView view_;
    BlockMode mode_ = BlockMode::draw;
    CutKeep keep_ = CutKeep::both;
    double grid_ = 0.5, pull_ = 1.0, wall_ = 0.2;
    std::string material_; // the drawn ones'
    std::unique_ptr<Draft> draft_;
    std::unique_ptr<Pull> pulled_;
    std::unique_ptr<Shift> shifted_;
    std::unique_ptr<Cut> cut_;
    // The corners held (their places in the block), an edge's two.
    std::optional<std::pair<ObjectKey, std::vector<glm::dvec3>>> points_;
    std::string refusal_; // why the last change was not made
    double refused_at_ = -10.0;
    std::string model_name_, model_error_;
    std::vector<Waiting> waiting_;
    bool has_mouse_ = false, window_open_ = false, gizmo_over_ = false, gizmo_dropped_ = false;
    Tool last_tool_ = Tool::select;
    int serial_ = 0;
};

} // namespace openrts::editor
