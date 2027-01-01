// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The graph window's forms (docs/graph-editor.md): the chosen node's, link's
// or several nodes' properties, the graph's own, its parameters and records
// (an animation's masks), each by its type in the schema. The simple values
// are the inspector's fields (field_ui.hpp); a parameter, a node, a name of
// a thing outside, conditions and lists have their own here. A value written
// in the file is marked, with a way back to what it is without it.

#include "graph_kind.hpp"

#include <openrts/graph/condition.hpp>
#include <openrts/graph/editing.hpp>

#include <imgui.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace openrts::editor {

struct GraphFormFrame {
    graph::Editing* editing = nullptr;
    GraphCompanion* companion = nullptr;
    const std::vector<graph::Message>* messages = nullptr;
    bool read_only = false;
};

class GraphForm {
public:
    // What is chosen on the canvas; nothing: the open graph's own.
    void draw_chosen(const GraphFormFrame& frame);
    // The parameters, then the document's records.
    void draw_parameters(const GraphFormFrame& frame);
    // At the frame's end: a value that was dragged is one step of the undo.
    void settle(graph::Editing& editing);
    [[nodiscard]] bool holding() const noexcept { return held_ != 0; }

    void ask_name() noexcept { name_focus_ = true; }
    void open_parameter(std::string name) { parameter_ = std::move(name), parameter_scroll_ = true; }

private:
    // Whose value a row is of: read, written, taken away.
    struct Slot {
        std::vector<std::optional<graph::Value>> values; // none: not written; copies: a change makes others
        [[nodiscard]] const graph::Value* first() const noexcept { return values.empty() || !values.front() ? nullptr : &*values.front(); }
        [[nodiscard]] bool written() const noexcept;
        std::function<void(const graph::Value&)> set;
        std::function<void()> unset;
    };
    void change(const GraphFormFrame& frame, const std::string& name, const std::function<void()>& work);
    void node(const GraphFormFrame& frame);
    void link(const GraphFormFrame& frame);
    void outer(const GraphFormFrame& frame);
    void problems(const GraphFormFrame& frame, const std::string& inside, const std::string& node, std::optional<std::size_t> link);
    void properties(const GraphFormFrame& frame, const std::vector<graph::PropertyType>& types, const std::vector<graph::Owner>& owners);
    void row(const GraphFormFrame& frame, const graph::PropertyType& type, const Slot& slot);
    void property(const GraphFormFrame& frame, const graph::PropertyType& type, const Slot& slot);
    void number_or_parameter(const GraphFormFrame& frame, const graph::PropertyType& type, const Slot& slot, const std::string& label);
    void names(const GraphFormFrame& frame, const graph::PropertyType& type, const Slot& slot, const std::string& label);
    void conditions(const GraphFormFrame& frame, const Slot& slot, const std::string& label);
    void texts(const GraphFormFrame& frame, const graph::PropertyType& type, const Slot& slot, const std::string& label);
    void parameter(const GraphFormFrame& frame, const graph::Parameter& parameter);
    void records(const GraphFormFrame& frame, const graph::PropertyType& type);
    void name_field(const GraphFormFrame& frame, const char* id, const std::string& now, const std::function<std::string(const std::string&)>& rename, bool focus = false);
    // The rows' table: begun when a row needs it, ended before what is as
    // wide as the form.
    bool rows();
    void no_rows();
    // A list to choose a name from, with a search when it is long. `other`:
    // what is typed there may be taken too.
    bool pick(const char* id, const std::string& now, const std::vector<GraphName>& names, std::string& out, bool other);

    bool table_ = false;
    bool of_chosen_ = false; // the chosen nodes' properties are being drawn
    ImGuiID held_ = 0; // the item whose drag is under way
    bool name_focus_ = false;
    std::string parameter_; // the one whose settings are open
    bool parameter_scroll_ = false;
    char search_[96]{};
    std::map<ImGuiID, bool> as_text_; // conditions written by hand
};

} // namespace openrts::editor
