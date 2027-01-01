// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A graph as a document (docs/graphs.md): what an editor shows and a file
// keeps, apart from whatever runs it. Nodes of a kind with typed properties,
// each at its place on a canvas; links between them, from a pin to a pin or
// from a node to a node; graphs inside nodes; the parameters given from
// outside. What kinds there are, which properties they have and what may be
// joined to what is a schema's (graph/schema.hpp): the document itself knows
// nothing of animation or scripts.
//
// The file is JSON5 (animgraph.json5 and the like):
//
//     {
//       version: 1,
//       kind: "animation",
//       parameters: [{ name: "speed", type: "float", default: 0, unit: "m/s" }],
//       nodes: [
//         { id: "body", kind: "machine", at: [0, 0], start: "stand",
//           nodes: [
//             { id: "stand", kind: "clip", at: [0, 0], clip: "stand" },
//             { id: "walk", kind: "clip", at: [240, 0], clip: "walk" },
//           ],
//           links: [{ from: "stand", to: "walk", when: ["speed > 0.2"], time: 0.25 }] },
//       ],
//     }
//
// Every member of a node or a link that is not the document's own (id, kind,
// at, note, nodes, links, any_at; from, to, note) is a property. Members the schema
// does not know are kept and written back: a file of a newer version does
// not lose them in an editor.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/core/json5.hpp>

namespace openrts::graph {

using Value = core::json5::Value;

// The document's format; a file of a later one is refused with a message.
inline constexpr int document_version = 1;

// Values made in code.
[[nodiscard]] Value boolean(bool value);
[[nodiscard]] Value number(double value);
[[nodiscard]] Value text(std::string value);
[[nodiscard]] Value list(std::vector<Value> items);
[[nodiscard]] bool same(const Value& a, const Value& b); // by content, not by the place in a file

struct Property {
    std::string name;
    Value value;
};

// A node's or a link's properties in the order they are written.
class Properties {
public:
    [[nodiscard]] const Value* find(std::string_view name) const noexcept;
    void set(std::string_view name, Value value);
    bool erase(std::string_view name);
    [[nodiscard]] const std::vector<Property>& all() const noexcept { return all_; }
    [[nodiscard]] bool empty() const noexcept { return all_.empty(); }
    // Read by kind, `otherwise` when it is not there or is of another kind.
    [[nodiscard]] double number_or(std::string_view name, double otherwise) const noexcept;
    [[nodiscard]] bool boolean_or(std::string_view name, bool otherwise) const noexcept;
    [[nodiscard]] std::string text_or(std::string_view name, std::string_view otherwise) const;

private:
    std::vector<Property> all_;
};

struct Point {
    float x = 0.0f, y = 0.0f; // to the right, down
    bool operator==(const Point&) const = default;
};

// From a node (any: "*", where the schema allows it) to a node of the same
// graph, by their ids; the pins' names, empty where the kind has none
// ("node.pin" in the file).
struct Link {
    std::string from, from_pin;
    std::string to, to_pin;
    std::string note;
    Properties properties;
    int line = 0, column = 0; // where it began in its file, 0 made in code
};

inline constexpr std::string_view any_node = "*";

struct Node {
    std::string id; // unique in its graph: a-z, A-Z, 0-9, _ and -
    std::string kind;
    std::optional<Point> at; // its place on the canvas; none: an editor finds one
    std::string note;
    Properties properties;
    // The graph inside it.
    std::vector<Node> nodes;
    std::vector<Link> links;
    // Where "any node" ("*") stands on the canvas of that graph, once it was
    // moved by hand; none: an editor finds a place.
    std::optional<Point> any_at;
    int line = 0, column = 0;
};

// What is given from outside (a speed, "the door is open").
enum class ParameterType : std::uint8_t { real, integer, boolean, trigger };
[[nodiscard]] std::string_view name_of(ParameterType type) noexcept; // float, int, bool, trigger
[[nodiscard]] std::optional<ParameterType> parameter_type(std::string_view name) noexcept;

struct Parameter {
    std::string name; // a-z, A-Z, 0-9, _
    ParameterType type = ParameterType::real;
    double otherwise = 0.0; // its value at the start (`default` in the file); a bool's 0 or 1
    std::optional<double> min, max;
    std::string unit, label;
    int line = 0, column = 0;
};

struct Document {
    std::string kind;  // whose schema: "animation"
    std::string label; // what the graph is, for people
    std::vector<Parameter> parameters;
    Properties properties; // the whole graph's (an animation's masks)
    std::vector<Node> nodes;
    std::vector<Link> links;
    std::optional<Point> any_at; // as a node's

    [[nodiscard]] const Parameter* parameter(std::string_view name) const noexcept;
};

// What was found in a file. `where` the node or link it is about
// ("body/walk", "body: stand -> walk"); line 0: the place is not known.
struct Message {
    enum class Severity : std::uint8_t { error, warning } severity = Severity::error;
    std::string text; // in the interface's language
    std::string where;
    int line = 0, column = 0;
    [[nodiscard]] std::string shown() const; // "line 12, column 5: body/walk: …"
};
[[nodiscard]] bool has_errors(const std::vector<Message>& messages) noexcept;

// A file read as far as it goes; what is wrong with it is said, never
// thrown. Nullopt: not even a JSON5 object of a known version.
[[nodiscard]] std::optional<Document> read(std::string_view json5, std::vector<Message>& messages);
// The file's text: read() gives the same document back.
[[nodiscard]] std::string write(const Document& document);
// Whether a file has comments: write() does not keep them.
[[nodiscard]] bool has_comments(std::string_view json5) noexcept;

// --- finding and editing (an editor's steps; each keeps the document whole) --

// A node by its path from the top ("body/walk"); null: none.
[[nodiscard]] const Node* find(const Document& document, std::string_view path) noexcept;
[[nodiscard]] Node* find(Document& document, std::string_view path) noexcept;
// The nodes and links of the graph inside `path` ("" the top's); null: none.
struct Graph {
    std::vector<Node>* nodes = nullptr;
    std::vector<Link>* links = nullptr;
    std::optional<Point>* any_at = nullptr;
    explicit operator bool() const noexcept { return nodes != nullptr; }
};
[[nodiscard]] Graph graph_in(Document& document, std::string_view path) noexcept;
// `wanted`, or it with the first number that is free among `nodes`.
[[nodiscard]] std::string free_id(const std::vector<Node>& nodes, std::string_view wanted);
[[nodiscard]] bool good_id(std::string_view id) noexcept;
// Another id: its links go with it. False: no such node, or the id is taken
// or not one. The properties that name a node (PropertyKind::node) are the
// schema's to know: rename_node (schema.hpp) sees to them too.
bool rename(Document& document, std::string_view path, std::string_view id);
// Taken out with the links to and from it.
bool erase(Document& document, std::string_view path);

} // namespace openrts::graph
