// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The graph window's MCP tools (docs/graph-editor.md, "MCP"): the same
// commands its canvas and its forms give, by names; whatever one call does
// is one step of the graph's undo.

#include "graph_window.hpp"

#include <openrts/core/virtual_path.hpp>
#include <openrts/project/project.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>

namespace openrts::editor {

namespace json5 = core::json5;
using graph::Owner;
using graph::Point;

namespace {

[[nodiscard]] std::string text_in(const json5::Value& args, const char* name) {
    const auto* v = args.find(name);
    return v && v->is_string() ? v->string : std::string();
}
[[nodiscard]] bool flag_in(const json5::Value& args, const char* name) {
    const auto* v = args.find(name);
    return v && v->is_boolean() && v->boolean;
}
[[nodiscard]] std::optional<Point> point_in(const json5::Value& args, const char* name) {
    const auto* v = args.find(name);
    if (!v || !v->is_array() || v->items.size() != 2 || !v->items[0].is_number() || !v->items[1].is_number()) return std::nullopt;
    return Point{static_cast<float>(v->items[0].number), static_cast<float>(v->items[1].number)};
}
[[nodiscard]] json5::Value point_value(const float x, const float y) {
    const auto tidy = [](const float v) { return mcp::number_value(std::round(static_cast<double>(v) * 100.0) / 100.0); };
    return mcp::array_value({tidy(x), tidy(y)});
}
[[nodiscard]] json5::Value properties_value(const graph::Properties& properties) {
    auto out = mcp::object_value();
    for (const auto& p : properties.all()) mcp::set_member(out, p.name, p.value);
    return out;
}
[[nodiscard]] graph::Properties properties_in(const json5::Value& args) {
    graph::Properties out;
    if (const auto* all = args.find("properties"); all && all->is_object())
        for (const auto& [name, value] : all->members) out.set(name, value);
    return out;
}
[[nodiscard]] std::string strict(const json5::Value& value) { return json5::write(value, {.strict = true}); }

[[nodiscard]] json5::Value messages_value(const std::vector<graph::Message>& messages) {
    std::vector<json5::Value> out;
    for (const auto& m : messages)
        out.push_back(mcp::object_value({{"severity", mcp::string_value(m.severity == graph::Message::Severity::error ? "error" : "warning")}, {"where", mcp::string_value(m.where)}, {"text", mcp::string_value(m.text)}}));
    return mcp::array_value(std::move(out));
}

[[nodiscard]] const char* kind_name(const graph::PropertyKind kind) {
    switch (kind) {
    case graph::PropertyKind::boolean: return "boolean";
    case graph::PropertyKind::integer: return "integer";
    case graph::PropertyKind::real: return "number";
    case graph::PropertyKind::text: return "text";
    case graph::PropertyKind::choice: return "choice";
    case graph::PropertyKind::point: return "[x, y]";
    case graph::PropertyKind::texts: return "list of texts";
    case graph::PropertyKind::parameter: return "a parameter's name";
    case graph::PropertyKind::node: return "a node's id";
    case graph::PropertyKind::reference: return "a name from outside";
    case graph::PropertyKind::entry: return "a record's name";
    case graph::PropertyKind::conditions: return "list of conditions";
    case graph::PropertyKind::records: return "list of records";
    }
    return "";
}

[[nodiscard]] json5::Value types_value(const std::vector<graph::PropertyType>& types) {
    auto out = mcp::object_value();
    for (const auto& type : types) {
        auto one = mcp::object_value({{"type", mcp::string_value(std::string(kind_name(type.kind)) + (type.or_parameter ? " or a parameter's name" : ""))}, {"label", mcp::string_value(type.label)}});
        if (type.required) mcp::set_member(one, "required", mcp::boolean_value(true));
        if (type.otherwise.kind != json5::Kind::null) mcp::set_member(one, "default", type.otherwise);
        if (!type.unit.empty()) mcp::set_member(one, "unit", mcp::string_value(type.unit));
        if (type.min) mcp::set_member(one, "min", mcp::number_value(*type.min));
        if (type.max) mcp::set_member(one, "max", mcp::number_value(*type.max));
        if (!type.refers.empty()) mcp::set_member(one, "of", mcp::string_value(type.refers));
        if (!type.choices.empty()) {
            std::vector<json5::Value> choices;
            for (const auto& [value, label] : type.choices) choices.push_back(mcp::string_value(value));
            mcp::set_member(one, "choices", mcp::array_value(std::move(choices)));
        }
        if (!type.fields.empty()) mcp::set_member(one, "fields", types_value(type.fields));
        mcp::set_member(out, type.name, std::move(one));
    }
    return out;
}

[[nodiscard]] json5::Value schema_value(const graph::Schema& schema) {
    const auto strings = [](const std::vector<std::string>& all) {
        std::vector<json5::Value> out;
        for (const auto& s : all) out.push_back(mcp::string_value(s));
        return mcp::array_value(std::move(out));
    };
    const auto node = [&](const graph::NodeKind& kind) {
        auto one = mcp::object_value({{"label", mcp::string_value(kind.label)}, {"properties", types_value(kind.properties)}});
        if (!kind.contains.empty()) mcp::set_member(one, "contains", strings(kind.contains));
        if (!kind.child_properties.empty()) mcp::set_member(one, "nodes_in_it_have", types_value(kind.child_properties));
        if (kind.links) mcp::set_member(one, "links", mcp::object_value({{"label", mcp::string_value(kind.links->label)}, {"from_any", mcp::boolean_value(kind.links->from_any)}, {"properties", types_value(kind.links->properties)}}));
        if (!kind.pins.empty()) {
            std::vector<json5::Value> pins;
            for (const auto& pin : kind.pins)
                pins.push_back(mcp::object_value({{"name", mcp::string_value(pin.name)}, {"type", mcp::string_value(pin.type)}, {"input", mcp::boolean_value(pin.input)}, {"many", mcp::boolean_value(pin.many)}}));
            mcp::set_member(one, "pins", mcp::array_value(std::move(pins)));
        }
        return one;
    };
    auto nodes = mcp::object_value();
    for (const auto& kind : schema.nodes) mcp::set_member(nodes, kind.name, node(kind));
    std::vector<json5::Value> parameters;
    for (const auto type : schema.parameters) parameters.push_back(mcp::string_value(std::string(graph::name_of(type))));
    return mcp::object_value({{"kind", mcp::string_value(schema.kind)}, {"properties", types_value(schema.properties)}, {"parameter_types", mcp::array_value(std::move(parameters))}, {"top", node(schema.top)}, {"nodes", std::move(nodes)}});
}

} // namespace

json5::Value GraphWindow::describe(GraphFile& file, const std::string& inside, const bool whole) {
    after_change(file);
    check(file);
    const auto& editing = *file.editing;
    const auto& document = editing.document();
    auto out = mcp::object_value({{"name", mcp::string_value(file.title())},
                                  {"kind", mcp::string_value(document.kind)},
                                  {"file", mcp::string_value(!file.place.source.empty() ? file.place.source : file.place.key())},
                                  {"unsaved", mcp::boolean_value(file.unsaved())},
                                  {"read_only", mcp::boolean_value(file.read_only)},
                                  {"inside", mcp::string_value(inside)},
                                  {"errors", mcp::number_value(static_cast<double>(file.errors()))},
                                  {"warnings", mcp::number_value(static_cast<double>(file.messages.size() - file.errors()))}});
    std::vector<json5::Value> parameters;
    for (const auto& p : document.parameters) {
        auto one = mcp::object_value({{"name", mcp::string_value(p.name)}, {"type", mcp::string_value(std::string(graph::name_of(p.type)))}, {"default", mcp::number_value(p.otherwise)}});
        if (p.min) mcp::set_member(one, "min", mcp::number_value(*p.min));
        if (p.max) mcp::set_member(one, "max", mcp::number_value(*p.max));
        if (!p.unit.empty()) mcp::set_member(one, "unit", mcp::string_value(p.unit));
        if (!p.label.empty()) mcp::set_member(one, "label", mcp::string_value(p.label));
        parameters.push_back(std::move(one));
    }
    mcp::set_member(out, "parameters", mcp::array_value(std::move(parameters)));
    mcp::set_member(out, "properties", properties_value(document.properties));
    const std::vector<graph::Node>* nodes = &document.nodes;
    const std::vector<graph::Link>* links = &document.links;
    if (!inside.empty())
        if (const auto* node = graph::find(document, inside)) nodes = &node->nodes, links = &node->links;
    const std::function<json5::Value(const std::vector<graph::Node>&)> nodes_value = [&](const std::vector<graph::Node>& all) {
        std::vector<json5::Value> list;
        for (const auto& n : all) {
            auto one = mcp::object_value({{"id", mcp::string_value(n.id)}, {"kind", mcp::string_value(n.kind)}, {"properties", properties_value(n.properties)}});
            if (n.at) mcp::set_member(one, "at", point_value(n.at->x, n.at->y));
            if (!n.note.empty()) mcp::set_member(one, "note", mcp::string_value(n.note));
            if (!n.nodes.empty() && !whole) mcp::set_member(one, "nodes_inside", mcp::number_value(static_cast<double>(n.nodes.size())));
            if (!n.nodes.empty() && whole) mcp::set_member(one, "nodes", nodes_value(n.nodes));
            if (!n.links.empty() && whole) mcp::set_member(one, "links_inside", mcp::number_value(static_cast<double>(n.links.size())));
            list.push_back(std::move(one));
        }
        return mcp::array_value(std::move(list));
    };
    mcp::set_member(out, "nodes", nodes_value(*nodes));
    std::vector<json5::Value> list;
    for (std::size_t i = 0; i < links->size(); ++i) {
        const auto& l = (*links)[i];
        const auto end = [](const std::string& id, const std::string& pin) { return mcp::string_value(pin.empty() ? id : id + "." + pin); };
        list.push_back(mcp::object_value({{"link", mcp::number_value(static_cast<double>(i))}, {"from", end(l.from, l.from_pin)}, {"to", end(l.to, l.to_pin)}, {"properties", properties_value(l.properties)}}));
    }
    mcp::set_member(out, "links", mcp::array_value(std::move(list)));
    return out;
}

std::string GraphWindow::run(GraphFile& file, const json5::Value& command, std::string& said) {
    auto& editing = *file.editing;
    const auto op = text_in(command, "op");
    const auto node = text_in(command, "node");
    const auto name = text_in(command, "name");
    // "node.pin".
    const auto end = [&](const char* member) {
        const auto whole = text_in(command, member);
        const auto dot = whole.find('.');
        return std::pair(whole.substr(0, dot), dot == std::string::npos ? std::string() : whole.substr(dot + 1));
    };
    const auto link = [&]() -> std::optional<std::size_t> {
        const auto* v = command.find("link");
        if (!v || !v->is_number() || v->number < 0.0 || v->number >= static_cast<double>(editing.links().size())) return std::nullopt;
        return static_cast<std::size_t>(v->number);
    };
    if (op == "enter") return editing.enter(text_in(command, "path")) ? "" : "no such graph: " + text_in(command, "path");
    if (op == "add") {
        std::string id;
        auto at = point_in(command, "at");
        if (!at) {
            // Beside those there are.
            at = Point{};
            for (const auto& box : file.canvas.laid().boxes)
                if (!box.is_any()) at->x = (std::max)(at->x, box.rect.max.x + 60.0f);
        }
        const auto error = editing.add(text_in(command, "kind"), *at, id, text_in(command, "id"), properties_in(command));
        said = id;
        return error;
    }
    if (op == "link") {
        const auto [from, from_pin] = end("from");
        const auto [to, to_pin] = end("to");
        return editing.link(from, from_pin, to, to_pin, properties_in(command));
    }
    if (op == "delete") {
        graph::Choice choice;
        if (!node.empty()) choice.nodes.push_back(node);
        if (const auto* all = command.find("nodes"); all && all->is_array())
            for (const auto& one : all->items)
                if (one.is_string()) choice.nodes.push_back(one.string);
        if (const auto one = link()) choice.links.push_back(*one);
        if (choice.empty()) return "say what: node, nodes or link";
        for (const auto& id : choice.nodes)
            if (!editing.node(id)) return "no such node: " + id;
        editing.choose(std::move(choice));
        return editing.erase_chosen();
    }
    if (op == "set" || op == "unset") {
        Owner owner;
        if (!node.empty()) {
            if (!editing.node(node)) return "no such node: " + node;
            owner = {.what = Owner::What::node, .node = node};
        } else if (command.find("link")) {
            const auto one = link();
            if (!one) return "no such link";
            owner = {.what = Owner::What::link, .link = *one};
        }
        if (!editing.type(owner, name)) return "no such property: " + name;
        if (op == "unset") return editing.unset({&owner, 1}, name), "";
        const auto* value = command.find("value");
        if (!value) return "a value is needed";
        editing.set({&owner, 1}, name, *value);
        return {};
    }
    if (op == "rename") return editing.rename(node, text_in(command, "to"));
    if (op == "move") {
        const auto at = point_in(command, "at");
        if (!at) return "at: [x, y] is needed";
        if (node == graph::any_node) return editing.place({}, *at, "Move"), "";
        if (!editing.node(node)) return "no such node: " + node;
        return editing.place({{node, *at}}, std::nullopt, "Move"), "";
    }
    if (op == "note") {
        if (!editing.node(node)) return "no such node: " + node;
        return editing.set_note({.what = Owner::What::node, .node = node}, text_in(command, "to")), "";
    }
    if (op == "arrange") {
        std::vector<std::pair<std::string, Point>> places;
        const auto graph = editing.canvas();
        const auto laid = graph::lay_out(graph, {});
        const auto start = graph_start(editing);
        const auto to = graph::arrange(laid, graph, start.empty() ? -1 : laid.box_of(start));
        std::optional<Point> any;
        for (std::size_t i = 0; i < laid.boxes.size() && i < to.size(); ++i) {
            if (laid.boxes[i].is_any()) any = to[i];
            else places.emplace_back(laid.boxes[i].id, to[i]);
        }
        return editing.place(places, any, "Put in order"), "";
    }
    if (op == "copy" || op == "duplicate") {
        graph::Choice choice;
        if (const auto* all = command.find("nodes"); all && all->is_array())
            for (const auto& one : all->items)
                if (one.is_string()) choice.nodes.push_back(one.string);
        if (choice.empty()) choice.nodes.push_back(node);
        for (const auto& id : choice.nodes)
            if (!editing.node(id)) return "no such node: " + id;
        editing.choose(std::move(choice));
        if (op == "duplicate") return editing.duplicate();
        clipboard_ = editing.copy();
        return {};
    }
    if (op == "paste") return clipboard_.empty() ? "nothing was copied (op copy)" : editing.paste(clipboard_, point_in(command, "at"));
    if (op == "parameter") {
        // Added when it is not there; what is said of it is set.
        const auto* now = editing.document().parameter(name);
        if (!now) {
            const auto type = graph::parameter_type(text_in(command, "type"));
            if (!type) return "type: float, int, bool or trigger";
            std::string made;
            if (const auto error = editing.add_parameter(*type, name, made); !error.empty()) return error;
            said = made;
            now = editing.document().parameter(made);
        }
        auto to = *now;
        if (const auto type = graph::parameter_type(text_in(command, "type"))) to.type = *type;
        const auto number = [&](const char* member, auto& value) {
            if (const auto* v = command.find(member); v && v->is_number()) value = v->number;
        };
        number("default", to.otherwise);
        number("min", to.min);
        number("max", to.max);
        if (command.find("unit")) to.unit = text_in(command, "unit");
        if (command.find("label")) to.label = text_in(command, "label");
        return editing.set_parameter(std::string(to.name), to);
    }
    if (op == "parameter_rename") return editing.rename_parameter(name, text_in(command, "to"));
    if (op == "parameter_delete") return editing.erase_parameter(name);
    const auto list = text_in(command, "list");
    if (op == "record") {
        // The same for a record of a list ("masks").
        bool there = false;
        if (const auto* all = editing.document().properties.find(list); all && all->is_array())
            for (const auto& record : all->items)
                if (const auto* own = record.find("name"); own && own->is_string() && own->string == name) there = true;
        auto made = name;
        if (!there)
            if (const auto error = editing.add_record(list, name, made); !error.empty()) return error;
        said = made;
        for (const auto properties = properties_in(command); const auto& p : properties.all())
            if (const auto error = editing.set_record(list, made, p.name, p.value); !error.empty()) return error;
        return {};
    }
    if (op == "record_rename") return editing.rename_record(list, name, text_in(command, "to"));
    if (op == "record_delete") return editing.erase_record(list, name);
    return "unknown op: " + op;
}

void GraphWindow::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto open_one = [this](const mcp::Reply& reply) -> GraphFile* {
        auto* file = shown();
        if (!file) reply(mcp::text_result("no graph is open (graph_open)", true));
        return file;
    };
    endpoint.add_tool({
        .name = "graph_open",
        .title = "Open a graph",
        .description = "Opens a graph file in the Graph window (docs/graph-editor.md), or shows it when it is open: a path in the open project's Content/ "
                       "(Models/man.animgraph.json5), in the game's files (GLOBAL/OPENRTS/PEOPLE/person.animgraph.json5: read only when it is not a mod's or the project's), or on "
                       "the disk. new: true makes the file first (in Content/, or on the disk). Without file: what is open. Answers with the graph as graph_read does.",
        .input_schema = object_schema({{"file", typed_schema("string", "The graph's path.")}, {"new", typed_schema("boolean", "Make a new graph there.")}}),
        .changes = false,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                const auto path = text_in(args, "file");
                if (path.empty()) {
                    std::vector<json5::Value> open;
                    for (const auto& f : files_)
                        open.push_back(mcp::object_value({{"name", mcp::string_value(f->title())}, {"file", mcp::string_value(!f->place.source.empty() ? f->place.source : f->place.key())}, {"unsaved", mcp::boolean_value(f->unsaved())}, {"shown", mcp::boolean_value(f.get() == shown())}}));
                    return reply(mcp::text_result(strict(mcp::object_value({{"open", mcp::array_value(std::move(open))}, {"window", mcp::boolean_value(open_)}}))));
                }
                std::error_code ec;
                const std::filesystem::path file(std::u8string(path.begin(), path.end()));
                const auto source = content() / file;
                if (flag_in(args, "new")) {
                    const auto* kind = graph_kind_of(path);
                    const auto to = file.is_absolute() || content().empty() ? file : source;
                    if (!kind) return reply(mcp::text_result("no graph's name: one ends with .animgraph.json5", true));
                    if (!to.is_absolute()) return reply(mcp::text_result("no project is open: give the whole path", true));
                    if (path.find("..") != std::string::npos) return reply(mcp::text_result("a path without ..", true));
                    if (std::filesystem::exists(to, ec)) return reply(mcp::text_result("there is such a file already", true));
                    GraphPlace place{.file = to};
                    if (to == source) place.source = path;
                    if (const auto error = open_text(*kind, std::move(place), graph::write(kind->fresh ? kind->fresh() : graph::Document{.kind = kind->schema->kind}), false); !error.empty())
                        return reply(mcp::text_result(error, true));
                    std::string error;
                    if (!save(*shown(), error)) return close(shown_), reply(mcp::text_result(error, true));
                    return reply(mcp::text_result(strict(describe(*shown(), {}, false))));
                }
                std::string error;
                if (file.is_absolute()) error = open_file(file);
                else if (!content().empty() && std::filesystem::is_regular_file(source, ec)) error = open_source(path);
                else error = open_game(path);
                if (!error.empty()) return reply(mcp::text_result(error, true));
                reply(mcp::text_result(strict(describe(*shown(), shown()->editing->inside(), false))));
            },
    });
    endpoint.add_tool({
        .name = "graph_read",
        .title = "The open graph",
        .description = "The graph shown in the Graph window: its parameters, its own properties, the nodes and the links of the graph inside the node `inside` (\"\" the top's; "
                       "none given: the one open on the canvas). whole: true with the nodes inside the nodes. schema: true with the kinds of nodes and links there are, their "
                       "properties, types and limits.",
        .input_schema = object_schema({{"inside", typed_schema("string", "A node's path (\"body\", \"body/walk\").")}, {"whole", typed_schema("boolean", "Everything below too.")}, {"schema", typed_schema("boolean", "The kinds there are.")}}),
        .changes = false,
        .call =
            [this, open_one](const json5::Value& args, const mcp::Reply& reply) {
                auto* file = open_one(reply);
                if (!file) return;
                const auto inside = args.find("inside") ? text_in(args, "inside") : file->editing->inside();
                if (!inside.empty() && !graph::find(file->editing->document(), inside)) return reply(mcp::text_result("no such node: " + inside, true));
                auto out = describe(*file, inside, flag_in(args, "whole"));
                if (flag_in(args, "schema")) mcp::set_member(out, "schema", schema_value(file->editing->schema()));
                reply(mcp::text_result(strict(out)));
            },
    });
    endpoint.add_tool({
        .name = "graph_edit",
        .title = "Change the open graph",
        .description = "Commands on the graph shown in the Graph window, one after another, all of them one step of its undo; when one cannot be done, none is. They go to the graph "
                       "open on the canvas (enter another). Each is {op, ...}: enter {path}; add {kind, id?, at?, properties?}; link {from, to, properties?} (ids, \"node.pin\", \"*\" from any); "
                       "delete {node | nodes | link}; set {node | link | neither: the graph's own, name, value}; unset {the same, name}; rename {node, to}; move {node, at}; note {node, to}; "
                       "arrange; copy {nodes}; paste {at?}; duplicate {nodes}; parameter {name, type, default?, min?, max?, unit?, label?} (adds or changes); parameter_rename {name, to}; "
                       "parameter_delete {name}; record {list, name, properties} (a mask: list \"masks\"); record_rename {list, name, to}; record_delete {list, name}. "
                       "graph_read with schema tells the kinds and the properties.",
        .input_schema = object_schema({{"commands", mcp::object_value({{"type", mcp::string_value("array")}, {"items", mcp::object_value({{"type", mcp::string_value("object")}})}, {"description", mcp::string_value("The commands.")}})}}, {"commands"}),
        .changes = true,
        .call =
            [this, open_one](const json5::Value& args, const mcp::Reply& reply) {
                auto* file = open_one(reply);
                if (!file) return;
                if (file->read_only) return reply(mcp::text_result("this graph is only looked at: one of the game's own files", true));
                const auto* commands = args.find("commands");
                if (!commands || !commands->is_array() || commands->items.empty()) return reply(mcp::text_result("commands: a list is needed", true));
                if (file->canvas.busy() || file->form.holding()) return reply(mcp::text_result("the person is dragging something on it now", true));
                std::vector<json5::Value> done;
                const auto error = file->editing->together(ui::tr("Changes through MCP"), [&]() -> std::string {
                    for (std::size_t i = 0; i < commands->items.size(); ++i) {
                        std::string said;
                        if (const auto why = run(*file, commands->items[i], said); !why.empty()) return "command " + std::to_string(i + 1) + ": " + why;
                        done.push_back(mcp::string_value(said.empty() ? "ok" : said));
                    }
                    return {};
                });
                if (!error.empty()) return reply(mcp::text_result(error + ". Nothing was changed.", true));
                open_ = show_ = true;
                after_change(*file);
                check(*file);
                reply(mcp::text_result(strict(mcp::object_value({{"done", mcp::array_value(std::move(done))}, {"problems", messages_value(file->messages)}}))));
            },
    });
    endpoint.add_tool({
        .name = "graph_check",
        .title = "What is wrong with the open graph",
        .description = "The problems of the graph shown in the Graph window, by its kind's rules and by the model it is shown on (an animation's clips and bones): severity, where, text.",
        .input_schema = object_schema({}),
        .changes = false,
        .call =
            [this, open_one](const json5::Value&, const mcp::Reply& reply) {
                auto* file = open_one(reply);
                if (!file) return;
                file->checked_once = false;
                check(*file);
                reply(mcp::text_result(strict(mcp::object_value({{"problems", messages_value(file->messages)}}))));
            },
    });
    endpoint.add_tool({
        .name = "graph_history",
        .title = "Undo, redo, save, close the open graph",
        .description = "action: undo or redo a step of the graph shown in the Graph window (its undo is its own), save its file, close it (refused with changes not saved unless discard is true).",
        .input_schema = object_schema({{"action", mcp::enum_schema({"undo", "redo", "save", "close"}, "What to do.")}, {"discard", typed_schema("boolean", "Close without saving.")}}, {"action"}),
        .changes = true,
        .call =
            [this, open_one](const json5::Value& args, const mcp::Reply& reply) {
                auto* file = open_one(reply);
                if (!file) return;
                const auto action = text_in(args, "action");
                if (action == "save") {
                    std::string error;
                    const bool saved = save(*file, error);
                    return reply(mcp::text_result(saved ? "saved" : error, !saved));
                }
                if (action == "close") {
                    after_change(*file);
                    if (file->unsaved() && !flag_in(args, "discard")) return reply(mcp::text_result("it is not saved: save it, or discard: true", true));
                    close(file->id);
                    return reply(mcp::text_result("closed"));
                }
                if (file->canvas.busy() || file->form.holding()) return reply(mcp::text_result("the person is dragging something on it now", true));
                const auto name = action == "undo" ? file->undo.undo_name() : file->undo.redo_name();
                if (!(action == "undo" ? file->undo.undo() : file->undo.redo())) return reply(mcp::text_result("nothing to " + action, true));
                after_change(*file);
                reply(mcp::text_result(action + ": " + name));
            },
    });
    endpoint.add_tool({
        .name = "graph_view",
        .title = "The graph's canvas",
        .description = "What the Graph window's canvas shows: opens the graph inside a node (inside), chooses nodes (choose), shows all of it or the chosen (show: all, chosen), sets the zoom "
                       "(0.08..2.5). Answers with the places of the nodes and the links' words on the screen, px.",
        .input_schema = object_schema({{"inside", typed_schema("string", "The graph to open, \"\" the top's.")},
                                       {"choose", mcp::object_value({{"type", mcp::string_value("array")}, {"items", typed_schema("string", "A node's id.")}, {"description", mcp::string_value("The nodes to choose.")}})},
                                       {"show", mcp::enum_schema({"all", "chosen"}, "What to bring in sight.")},
                                       {"zoom", typed_schema("number", "The zoom, 1 is 100 %.")},
                                       {"full", typed_schema("boolean", "The window over the whole editor, or in its place.")}}),
        .changes = false,
        .call =
            [this, open_one](const json5::Value& args, const mcp::Reply& reply) {
                auto* file = open_one(reply);
                if (!file) return;
                auto& canvas = file->canvas;
                if (args.find("inside") && !file->editing->enter(text_in(args, "inside"))) return reply(mcp::text_result("no such graph: " + text_in(args, "inside"), true));
                if (const auto* all = args.find("choose"); all && all->is_array()) {
                    graph::Choice choice;
                    for (const auto& one : all->items)
                        if (one.is_string()) choice.nodes.push_back(one.string);
                    file->editing->choose(std::move(choice));
                }
                if (const auto show = text_in(args, "show"); show == "all") canvas.show_all();
                else if (show == "chosen") canvas.show_chosen();
                if (const auto* zoom = args.find("zoom"); zoom && zoom->is_number()) canvas.set_zoom(static_cast<float>(zoom->number));
                open_ = show_ = true;
                if (const auto* full = args.find("full"); full && full->is_boolean()) set_full(full->boolean);
                canvas.settle(canvas_frame(*file));
                std::vector<json5::Value> nodes, links;
                for (const auto& box : canvas.laid().boxes) {
                    const auto low = canvas.on_screen(box.rect.min), high = canvas.on_screen(box.rect.max);
                    auto one = mcp::object_value({{"id", mcp::string_value(box.id)}, {"from", point_value(low.x, low.y)}, {"to", point_value(high.x, high.y)}});
                    if (box.handle) {
                        const auto at = canvas.on_screen(*box.handle);
                        mcp::set_member(one, "handle", point_value(at.x, at.y));
                    }
                    nodes.push_back(std::move(one));
                }
                for (const auto& wire : canvas.laid().wires) {
                    const auto at = canvas.on_screen(wire.point(0.5f));
                    links.push_back(mcp::object_value({{"link", mcp::number_value(static_cast<double>(wire.link))}, {"middle", point_value(at.x, at.y)}, {"words", mcp::string_value(wire.text)}}));
                }
                reply(mcp::text_result(strict(mcp::object_value({{"inside", mcp::string_value(file->editing->inside())},
                                                                 {"canvas", mcp::object_value({{"at", point_value(canvas.origin().x, canvas.origin().y)}, {"size", point_value(canvas.room().x, canvas.room().y)}})},
                                                                 {"zoom", mcp::number_value(std::round(canvas.zoom() * 1000.0) / 1000.0)},
                                                                 {"draw_ms", mcp::number_value(std::round(canvas.draw_ms() * 1000.0) / 1000.0)},
                                                                 {"nodes", mcp::array_value(std::move(nodes))},
                                                                 {"links", mcp::array_value(std::move(links))}}))));
            },
    });
    endpoint.add_tool({
        .name = "graph_preview",
        .title = "The model that plays the open graph",
        .description = "The Graph window's preview of an animation graph: model (a name or an id of those it lists), colours, parameters {name: value}, fire (a trigger), state (a state's "
                       "path made the current one: \"body/walk\"), play (false: it stands), speed 0..2, step (seconds to go on at once), anew, bones (drawn over it), yaw, pitch, distance "
                       "(the eye, radians and m). Answers with what plays now: the nodes with their weights and phases, the parameters, the last events.",
        .input_schema = object_schema({{"model", typed_schema("string", "The model to show.")},
                                       {"colours", typed_schema("number", "A person's set of colours, from 0.")},
                                       {"parameters", typed_schema("object", "The parameters' values.")},
                                       {"fire", typed_schema("string", "A trigger to pull.")},
                                       {"state", typed_schema("string", "The state to be in.")},
                                       {"play", typed_schema("boolean", "Whether its time goes.")},
                                       {"speed", typed_schema("number", "How fast.")},
                                       {"step", typed_schema("number", "Seconds to go on at once.")},
                                       {"anew", typed_schema("boolean", "From the beginning.")},
                                       {"bones", typed_schema("boolean", "The bones drawn over it.")},
                                       {"yaw", typed_schema("number", "Round it, radians: 0 before its face.")},
                                       {"pitch", typed_schema("number", "Up, radians.")},
                                       {"distance", typed_schema("number", "How far the eye is, m.")}}),
        .changes = false,
        .call =
            [this, open_one](const json5::Value& args, const mcp::Reply& reply) {
                auto* file = open_one(reply);
                if (!file) return;
                auto out = mcp::object_value();
                const auto error = file->companion->tool(args, out);
                reply(mcp::text_result(error.empty() ? strict(out) : error, !error.empty()));
            },
    });
}

} // namespace openrts::editor
