// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What a kind of graph is made of (docs/graphs.md): its kinds of nodes and
// links with their properties, each with a type, a label, limits and a
// value it has when nothing is written. From it an editor makes its lists,
// its forms and its checks, and a file is checked before anything runs it.
//
// The labels are English and shown through tr(), as reflect::Meta's.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/graph/document.hpp>

namespace openrts::graph {

enum class PropertyKind : std::uint8_t {
    boolean,
    integer,
    real,
    text,       // any text
    choice,     // one of `choices`
    point,      // two numbers
    texts,      // a list of texts
    parameter,  // a parameter of the graph by its name, of one of `parameters` types
    node,       // a node of the graph inside this one, by its id; not written: its first
    reference,  // the name of a thing outside the graph: `refers` says of what ("clip")
    entry,      // the `name` of a record in the document's property `refers` ("masks")
    conditions, // a list of condition lines (graph/condition.hpp)
    records,    // a list of structures of `fields`; the first field named "name" names each
};

struct PropertyType {
    std::string name;
    PropertyKind kind = PropertyKind::real;
    std::string label;
    std::string unit;
    // What it is when the file says nothing (null: nothing, and `required`
    // says whether that is allowed).
    Value otherwise;
    bool required = false;
    std::optional<double> min, max;
    std::vector<std::pair<std::string, std::string>> choices; // the value, its label
    // A reference's and an entry's (above); a text's and a list of texts':
    // of what the names an editor offers are ("bone"), "" any text.
    std::string refers;
    std::vector<ParameterType> parameters;
    // A number may be a parameter's name instead, whose value it takes.
    bool or_parameter = false;
    std::vector<PropertyType> fields; // records
};

// A place on a node a link comes to or goes from (a script's; an
// animation's nodes are joined whole and have none).
struct Pin {
    std::string name;
    std::string label;
    std::string type; // only pins of one type are joined; "" any
    bool input = true;
    bool many = false; // more than one link may come to it
};

struct LinkKind {
    std::string name;
    std::string label;
    std::vector<PropertyType> properties;
    bool from_any = false; // from: "*"
    bool to_itself = false;
    bool pins = false; // it joins pins, not whole nodes
};

struct NodeKind {
    std::string name;
    std::string label;
    std::string group; // the list an editor shows it in
    std::vector<PropertyType> properties;
    std::vector<Pin> pins;
    // The graph inside it: which kinds of nodes it takes (none: it has no
    // graph inside), what each of them has besides its own properties (a
    // blend space's points: each clip's value), what its links are.
    std::vector<std::string> contains;
    std::vector<PropertyType> child_properties;
    std::optional<LinkKind> links;
    std::size_t least = 0; // nodes inside it at the least
    // For a canvas: the order of the nodes inside it means something (an
    // animation's layers, the lowest first); the property of theirs that is
    // their place in its own space, a number or a point (a blend's "value").
    bool ordered = false;
    std::string place_by;
};

struct Schema {
    std::string kind;
    std::string label;
    std::vector<PropertyType> properties; // the document's own
    std::vector<ParameterType> parameters;
    std::vector<NodeKind> nodes;
    NodeKind top; // the document as a node: what lies in it (contains, child_properties, links, least)

    [[nodiscard]] const NodeKind* node(std::string_view name) const noexcept;
};

// The type of a node's property: its kind's, else what the graph it lies in
// (`outer`) gives its nodes. Null: no such property.
[[nodiscard]] const PropertyType* property_type(const NodeKind& kind, const NodeKind& outer, std::string_view name) noexcept;

// Everything wrong with a document by its schema: unknown kinds and
// properties, values of a wrong type or out of their limits, names that
// lead nowhere, links that may not be. Errors: it cannot run; warnings: it
// runs without what is said.
[[nodiscard]] std::vector<Message> check(const Document& document, const Schema& schema);

// As rename() (document.hpp), with the properties that name the node.
bool rename_node(Document& document, const Schema& schema, std::string_view path, std::string_view id);
// A parameter renamed everywhere: in the properties and in the conditions.
bool rename_parameter(Document& document, const Schema& schema, std::string_view from, std::string_view to);

// How many properties and conditions name a parameter.
[[nodiscard]] std::size_t uses_of_parameter(const Document& document, const Schema& schema, std::string_view name);

// The same for a record of a list of the document's (`list`: "masks") and
// the properties that name it (PropertyKind::entry).
bool rename_entry(Document& document, const Schema& schema, std::string_view list, std::string_view from, std::string_view to);
[[nodiscard]] std::size_t uses_of_entry(const Document& document, const Schema& schema, std::string_view list, std::string_view name);

// Every property written in the document that the schema knows, the fields
// of records before their list.
void each_property(Document& document, const Schema& schema, const std::function<void(Value& value, const PropertyType& type)>& f);

// A node of a kind with the properties it must have, to be put in a graph.
[[nodiscard]] Node make_node(const Schema& schema, std::string_view kind, std::string id, Point at);

} // namespace openrts::graph
