// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What a kind of graph adds to the graph window (docs/graph-editor.md). The
// window (graph_window.hpp), its canvas and its forms take everything from
// the kind's schema (graph/schema.hpp) and know no kind by its name; what a
// schema cannot say is asked here: the names outside the graph its
// properties may have, the checks beyond the schema, what is shown beside
// it, what of it runs now. A new kind: its schema, a GraphCompanion where
// the default is not enough, a line in graph_kinds() (graph_kind.cpp).

#include <openrts/editor/host.hpp>
#include <openrts/graph/document.hpp>
#include <openrts/graph/editing.hpp>
#include <openrts/graph/schema.hpp>
#include <openrts/ui/look.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::editor {

// Where a graph is from.
struct GraphPlace {
    std::filesystem::path file; // on the disk; empty: in an archive of the game's files, or in no file yet
    std::string game;           // its path in the game's files; "" not one of them
    std::string source;         // its path in the open project's Content/; "" not there

    [[nodiscard]] std::string name() const; // the file's, without the folders
    // What it is told by from the others open: the source, the game's path, the disk's.
    [[nodiscard]] std::string key() const;
};

struct GraphFrame {
    const Bridge* bridge = nullptr;
    std::shared_ptr<const core::Vfs> vfs;
    std::filesystem::path content;  // the open project's Content; empty: none is open
    std::filesystem::path settings; // where the editor keeps its own files
    float seconds = 0.0f;           // since the last frame
};

// A name a property may have, and what is said beside it ("0.96 s").
struct GraphName {
    std::string name, note;
};

// What of a graph runs now, for its canvas.
struct GraphLive {
    struct Node {
        float weight = 0.0f; // how much of what comes out is its, 0..1
        float phase = -1.0f; // how far it is along its own course, 0..1; below 0: it has none
        bool current = false; // the state it is in or goes to
    };
    struct Link {
        float share = 0.0f; // how far along it, 0..1
    };
    std::map<std::string, Node, std::less<>> nodes; // by path
    std::map<std::string, std::map<std::size_t, Link>, std::less<>> links; // by the graph's path and the link's place
};

// One graph that is open, as its kind sees it.
class GraphCompanion {
public:
    virtual ~GraphCompanion() = default;

    // Once a frame while its window is shown. `revision`: another one when
    // the document changed.
    virtual void update(const GraphFrame& /*frame*/, const GraphPlace& /*place*/, const graph::Document& /*document*/, std::uint64_t /*revision*/) {}

    // The names a property that refers to `what` may have; empty: not known
    // (it is typed in).
    [[nodiscard]] virtual std::vector<GraphName> names(std::string_view /*what*/) const { return {}; }
    // Grows when names() or check() may answer otherwise.
    [[nodiscard]] virtual std::uint64_t names_version() const { return 0; }
    // What is wrong with a document its schema has nothing against.
    [[nodiscard]] virtual std::vector<graph::Message> check(const graph::Document& /*document*/) { return {}; }

    [[nodiscard]] virtual ui::look::Icon icon(const graph::NodeKind& /*kind*/) const { return ui::look::Icon::file; }
    // Under the chosen node's form: what is known of it besides its
    // properties (a clip's length and events).
    virtual void draw_facts(const std::string& /*path*/, const graph::Node& /*node*/) {}

    // What is shown beside the canvas; a kind without one has no such panel.
    [[nodiscard]] virtual bool has_preview() const { return false; }
    // `size` the panel's.
    virtual void draw_preview(ImVec2 /*size*/) {}
    // Beside a parameter in the list: its value there, changed by hand. As
    // wide as the next item.
    virtual void draw_parameter(const graph::Parameter& /*parameter*/) {}
    [[nodiscard]] virtual const GraphLive* live() const { return nullptr; }
    // "Make this state the current one": "" the kind's word for it is not
    // asked for; the node's path given, done.
    [[nodiscard]] virtual bool may_enter(const graph::Document& /*document*/, std::string_view /*path*/) const { return false; }
    virtual void enter(std::string_view /*path*/) {}
    virtual void shown(bool /*visible*/) {} // the panel closed: its picture may go
    // MCP's graph_preview: what it is asked, what it is at. "" done, else why not.
    [[nodiscard]] virtual std::string tool(const core::json5::Value& /*arguments*/, core::json5::Value& /*out*/) { return "this kind of graph has no preview"; }
};

struct GraphKind {
    const graph::Schema* schema = nullptr;
    std::string extension;     // ".animgraph.json5"
    const char* what = "";     // "Animation graph": the list "Create" (English, for tr())
    std::string file;          // a new one's name, without the extension
    std::function<graph::Document()> fresh;
    std::function<std::unique_ptr<GraphCompanion>()> companion; // none: GraphCompanion itself
};

[[nodiscard]] std::span<const GraphKind> graph_kinds();
// By a file's name; null: no graph of a known kind.
[[nodiscard]] const GraphKind* graph_kind_of(std::string_view file);
// Another kind put among them (the tests' own).
void add_graph_kind(GraphKind kind);

} // namespace openrts::editor
