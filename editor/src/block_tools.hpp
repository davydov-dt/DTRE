// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's figures (docs/editor.md, "Figures"): a cube, a plane, a
// wedge, a cylinder, a ball and stairs put on the ground with a click, their
// sizes in metres by the Inspector's fields and by the handles at their
// sides, a material on each face or on all of them, laid by metres. A figure
// is an object of the tile's scene with a scene::Block (scene/block.hpp):
// everything else about it - the choice, the gizmo, the copies, the prefabs -
// is every object's. The host (host.cpp) runs it.

#include <openrts/core/json5.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/scene/block.hpp>

#include "picture_view.hpp"

#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace openrts::editor {

class MaterialWindow;
class ObjectsEditor;

struct BlockFrame {
    const FrameState* frame = nullptr;
    const Bridge* bridge = nullptr;
    const Snapping* snap = nullptr;
    Tab tab = Tab::edit;
    Tool tool = Tool::select;
};

enum class FigureKind : std::uint8_t { box, plane, wedge, cylinder, ball, stairs };
inline constexpr std::size_t figure_kinds = 6;
// Its name in the interface's language.
[[nodiscard]] std::string figure_name(FigureKind kind);
// What one is made of, as it is put first: of the size given, or its own.
[[nodiscard]] std::vector<World::FigurePart> figure_parts(FigureKind kind, const std::optional<glm::dvec3>& size = std::nullopt, std::uint32_t sides = 24);
// What a face is called: "Top", "Left", "Side", "Face 7".
[[nodiscard]] std::string face_name(const scene::BlockShape& block, std::size_t face);
// Made `size` along one of its axes by its high or its low side, the other
// side and the pictures staying where they are. `with_origin`: its origin
// goes on standing where it stood in it (the middle of the bottom); how far
// it went, in the metres it had: the object goes there.
glm::dvec3 stretch_block(scene::BlockShape& block, int axis, bool high, double size, bool with_origin);

class BlockTools {
public:
    BlockTools(ObjectsEditor& objects, MaterialWindow& materials);
    ~BlockTools();
    BlockTools(const BlockTools&) = delete;
    BlockTools& operator=(const BlockTools&) = delete;

    void update(const BlockFrame& frame);
    // The menu's lines, one a figure: true when one was taken (it now
    // follows the mouse over the picture till a click puts it).
    bool figure_menu();
    void begin_figure(FigureKind kind);
    [[nodiscard]] bool placing() const noexcept { return placing_.has_value(); }
    // In the Edit panel, before the objects': the figure being put, the
    // handles, the chosen face.
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered);
    // The Scale tool's gizmo is not there: the handles are.
    [[nodiscard]] bool has_handles();
    // The Inspector's fields for chosen figures: what was changed ("" nothing).
    std::string inspector(std::span<const ObjectKey> keys, bool read_only);
    // A click on a figure chosen already: the face there chosen, again: all.
    void clicked_again(const ObjectKey& key, float x, float y);
    // A material over a figure in the picture (0..1): on which face it is, or
    // that it is on all of them; laid when `drop`. None: past its edge.
    std::optional<std::string> material_over(const ObjectKey& key, float x, float y, bool whole, const std::string& material, bool drop);
    bool escape();
    [[nodiscard]] bool has_mouse() const noexcept { return has_mouse_ || placing_.has_value(); }
    // The tool's line over the picture while a figure is being put.
    [[nodiscard]] std::string status() const;
    void add_tools(mcp::Endpoint& endpoint);

    // The work itself (the picture, MCP, the tests).
    // Where the mouse's ray meets the ground or a figure.
    struct Surface {
        glm::dvec3 place{0.0}, normal{0.0, 1.0, 0.0}; // of the scene
        std::optional<ObjectKey> block;
        std::size_t face = 0, part = 0; // the block's face, its geometry's
    };
    [[nodiscard]] std::optional<Surface> under(ImVec2 screen, const std::optional<ObjectKey>& but);
    [[nodiscard]] const scene::BlockGeometry& geometry(const ObjectKey& key, const scene::BlockShape& block);
    // A face lit over the picture (none: all of them).
    void draw_face(ImDrawList* list, const ObjectKey& key, std::optional<std::size_t> face, ImU32 colour);
    // A figure as MCP tells it (`corners`: with its corners), and a face as
    // MCP names it, by its name or its number.
    [[nodiscard]] core::json5::Value describe(const ObjectKey& key, bool corners = false);
    [[nodiscard]] static std::optional<std::size_t> face_named(const scene::BlockShape& block, const core::json5::Value& value, std::string& error);
    [[nodiscard]] std::optional<std::size_t> chosen_face(const ObjectKey& key) const;
    void choose_face(const ObjectKey& key, std::optional<std::size_t> face);

private:
    struct Drag;
    struct Placing {
        FigureKind kind = FigureKind::box;
        std::optional<ObjectKey> ghost;
        std::string error;
    };
    struct Shown { // a block's geometry, while the block is the same
        scene::BlockShape shape;
        scene::BlockGeometry geometry;
    };

    [[nodiscard]] World& world() const;
    [[nodiscard]] const scene::Block* block(const ObjectKey& key) const;
    // The only one chosen, when it is a figure that may be changed.
    [[nodiscard]] std::optional<ObjectKey> chosen() const;
    // The figures of the scenes round the camera (the open prefab's).
    [[nodiscard]] const std::vector<ObjectKey>& near_by();
    [[nodiscard]] std::optional<scene::BlockHit> hit(const ObjectKey& key, const PictureView::Ray& ray);
    void put_ghost(ImVec2 mouse);
    void place(bool more);
    void drop_ghost();
    // The chosen blocks (a group's too) by their own edges, not a model's box.
    void draw_chosen(ImDrawList* list);
    void draw_handles(ImVec2 pos, ImVec2 size, bool hovered);

    ObjectsEditor& objects_;
    MaterialWindow& materials_;
    BlockFrame frame_;
    PictureView view_;
    std::map<ObjectKey, Shown> shown_;
    std::vector<ObjectKey> near_by_;
    std::uint64_t near_seen_ = ~0ull;
    std::optional<Placing> placing_;
    std::unique_ptr<Drag> drag_;
    std::optional<std::pair<ObjectKey, std::size_t>> face_;
    // The face a material is held over, and in which frame.
    std::optional<std::pair<ObjectKey, std::optional<std::size_t>>> over_;
    int over_frame_ = -10;
    bool has_mouse_ = false;
};

} // namespace openrts::editor
