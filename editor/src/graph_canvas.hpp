// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The graph window's canvas (docs/graph-editor.md): what graph/canvas.hpp
// lays out drawn with ImGui, and the mouse's work on it turned into
// graph::Editing's commands. It knows no kind of graph: all it says comes
// from the schema and the GraphCompanion.

#include "graph_kind.hpp"

#include <openrts/graph/canvas.hpp>
#include <openrts/graph/editing.hpp>

#include <imgui.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::editor {

struct GraphCanvasFrame {
    graph::Editing* editing = nullptr;
    GraphCompanion* companion = nullptr;
    const std::vector<graph::Message>* messages = nullptr; // what is wrong, marked on the nodes and the links
    std::uint64_t messages_version = 0;
    const GraphLive* live = nullptr;
    bool read_only = false;
};

// A node's lines and a link's words, by the schema (the MCP tools say the same).
[[nodiscard]] std::vector<std::string> graph_node_lines(const graph::Schema& schema, const graph::NodeKind& outer, const graph::Node& node);
[[nodiscard]] std::string graph_link_words(const graph::NodeKind& outer, const graph::Link& link);
// The colours the groups of a schema's nodes and its types of pins have.
[[nodiscard]] ImVec4 graph_group_colour(const graph::Schema& schema, std::string_view group);
[[nodiscard]] ImVec4 graph_pin_colour(const graph::Schema& schema, std::string_view type);
// The node a graph begins with (its kind's property that names one); "" none.
[[nodiscard]] std::string graph_start(const graph::Editing& editing);

class GraphCanvas {
public:
    void draw(const GraphCanvasFrame& frame, ImVec2 size);
    // The nodes' places and the view as the next frame draws them.
    void settle(const GraphCanvasFrame& frame);
    // Its keys, while the graph window has them.
    void keys(const GraphCanvasFrame& frame);

    void show_all() noexcept { ask_all_ = true; }
    void show_chosen() noexcept { ask_chosen_ = true; }
    // The list of nodes to add, at a button of the window's.
    void ask_add() noexcept { ask_add_ = true; }
    void copy(const GraphCanvasFrame& frame, bool cut);
    void paste(const GraphCanvasFrame& frame);
    void arrange(const GraphCanvasFrame& frame);
    void align(const GraphCanvasFrame& frame, graph::Align how);
    // Something is being dragged.
    [[nodiscard]] bool busy() const noexcept { return hand_ != Hand::none && hand_ != Hand::pressed; }
    // A node asked to be renamed (F2, its menu): taken by the window's form.
    [[nodiscard]] bool take_rename() noexcept { return std::exchange(rename_, false); }
    // Something on the canvas was chosen by hand since asked last.
    [[nodiscard]] bool take_picked() noexcept { return std::exchange(picked_, false); }

    // Where things are, for MCP and the tests.
    [[nodiscard]] const graph::Canvas& laid() const noexcept { return laid_; }
    [[nodiscard]] ImVec2 on_screen(graph::Point p) const noexcept;
    [[nodiscard]] ImVec2 origin() const noexcept { return origin_; }
    [[nodiscard]] ImVec2 room() const noexcept { return room_; }
    [[nodiscard]] float zoom() const noexcept { return zoom_; }
    void set_zoom(float zoom) noexcept { ask_zoom_ = zoom; }
    [[nodiscard]] float draw_ms() const noexcept { return draw_ms_; }

private:
    enum class Hand : unsigned char { none, pressed, move, box, link, relink, minimap };

    void lay(const GraphCanvasFrame& frame);
    void marks(const GraphCanvasFrame& frame);
    void mouse(const GraphCanvasFrame& frame, bool hovered);
    void drop_link(const GraphCanvasFrame& frame);
    void menu(const GraphCanvasFrame& frame);
    void add_list(const GraphCanvasFrame& frame);
    void draw_grid(ImDrawList& list) const;
    void draw_wires(ImDrawList& list, const GraphCanvasFrame& frame);
    void draw_wire(ImDrawList& list, const graph::Wire& wire, ImU32 colour, float thick, bool arrow) const;
    void draw_node(ImDrawList& list, const GraphCanvasFrame& frame, const graph::NodeBox& box);
    void draw_pulled(ImDrawList& list, const GraphCanvasFrame& frame);
    void draw_minimap(const GraphCanvasFrame& frame);
    void draw_zoom();
    void toggle(const GraphCanvasFrame& frame, const graph::Hit& hit, bool add);
    [[nodiscard]] graph::Point at_mouse() const;
    [[nodiscard]] graph::Point on_canvas(ImVec2 screen) const noexcept;
    [[nodiscard]] float scale() const noexcept; // pixels a unit
    [[nodiscard]] graph::Rect chosen_bounds(const graph::Editing& editing) const;

    graph::Canvas laid_;
    std::string laid_key_;
    std::map<std::string, graph::CanvasView> views_; // by the graph's path
    std::optional<graph::CanvasView> whole_;         // as "show all" left it
    graph::Point whole_in_{};                        // in a window of this size, units
    std::string inside_;
    bool entered_ = false; // inside_ was shown already
    ImVec2 origin_{}, room_{};
    float zoom_ = 1.0f;
    float draw_ms_ = 0.0f;

    // What is wrong, by the path and by the open graph's link: true an error.
    std::map<std::string, bool, std::less<>> node_marks_;
    std::map<std::size_t, bool> link_marks_;
    std::string marks_key_;

    Hand hand_ = Hand::none;
    graph::Hit hover_, pressed_;
    graph::Point press_;                 // on the canvas
    std::optional<graph::Point> any_was_; // where the "any node" source stood as the drag began
    graph::Choice box_before_;
    std::size_t relinked_ = 0;
    bool relink_end_ = true;
    bool panning_ = false, pan_moved_ = false;
    graph::Hit pan_on_; // what was under the button as it was pressed

    bool ask_all_ = false, ask_chosen_ = false, ask_add_ = false, rename_ = false, picked_ = false;
    std::optional<float> ask_zoom_;

    // The list of nodes to add: where, and what it is linked with.
    struct Adding {
        graph::Point at;
        std::string other, pin; // "" with nothing
        bool to_it = true;
    } adding_;
    bool open_add_ = false, open_menu_ = false;
    ImVec2 add_from_{}; // the list's place on the screen
    float add_high_ = 0.0f;
    char search_[96]{};
    int row_ = 0;
};

} // namespace openrts::editor
