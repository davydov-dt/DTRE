// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/graph/document.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <set>

#include <openrts/ui/text.hpp>

namespace openrts::graph {

namespace json5 = core::json5;
using ui::tr;
using ui::trf;

Value boolean(const bool value) {
    Value v;
    v.kind = json5::Kind::boolean;
    v.boolean = value;
    return v;
}

Value number(const double value) {
    Value v;
    v.kind = json5::Kind::number;
    v.number = value;
    return v;
}

Value text(std::string value) {
    Value v;
    v.kind = json5::Kind::string;
    v.string = std::move(value);
    return v;
}

Value list(std::vector<Value> items) {
    Value v;
    v.kind = json5::Kind::array;
    v.items = std::move(items);
    return v;
}

bool same(const Value& a, const Value& b) {
    if (a.kind != b.kind) return false;
    switch (a.kind) {
    case json5::Kind::null: return true;
    case json5::Kind::boolean: return a.boolean == b.boolean;
    case json5::Kind::number: return a.number == b.number || (std::isnan(a.number) && std::isnan(b.number));
    case json5::Kind::string: return a.string == b.string;
    case json5::Kind::array:
        return std::equal(a.items.begin(), a.items.end(), b.items.begin(), b.items.end(), [](const Value& x, const Value& y) { return same(x, y); });
    case json5::Kind::object:
        return std::equal(a.members.begin(), a.members.end(), b.members.begin(), b.members.end(),
                          [](const auto& x, const auto& y) { return x.first == y.first && same(x.second, y.second); });
    }
    return false;
}

// --- the properties -----------------------------------------------------------

const Value* Properties::find(const std::string_view name) const noexcept {
    for (const auto& property : all_)
        if (property.name == name) return &property.value;
    return nullptr;
}

void Properties::set(const std::string_view name, Value value) {
    for (auto& property : all_)
        if (property.name == name) {
            property.value = std::move(value);
            return;
        }
    all_.push_back({std::string(name), std::move(value)});
}

bool Properties::erase(const std::string_view name) {
    return std::erase_if(all_, [&](const Property& property) { return property.name == name; }) > 0;
}

double Properties::number_or(const std::string_view name, const double otherwise) const noexcept {
    const auto* v = find(name);
    return v && v->is_number() ? v->number : otherwise;
}

bool Properties::boolean_or(const std::string_view name, const bool otherwise) const noexcept {
    const auto* v = find(name);
    return v && v->is_boolean() ? v->boolean : otherwise;
}

std::string Properties::text_or(const std::string_view name, const std::string_view otherwise) const {
    const auto* v = find(name);
    return v && v->is_string() ? v->string : std::string(otherwise);
}

std::string_view name_of(const ParameterType type) noexcept {
    switch (type) {
    case ParameterType::real: return "float";
    case ParameterType::integer: return "int";
    case ParameterType::boolean: return "bool";
    case ParameterType::trigger: return "trigger";
    }
    return "float";
}

std::optional<ParameterType> parameter_type(const std::string_view name) noexcept {
    for (const auto type : {ParameterType::real, ParameterType::integer, ParameterType::boolean, ParameterType::trigger})
        if (name_of(type) == name) return type;
    return std::nullopt;
}

const Parameter* Document::parameter(const std::string_view name) const noexcept {
    for (const auto& p : parameters)
        if (p.name == name) return &p;
    return nullptr;
}

std::string Message::shown() const {
    std::string out;
    if (line > 0) out = trf("line %d, column %d", line, column) + ": ";
    if (!where.empty()) out += where + ": ";
    return out + text;
}

bool has_errors(const std::vector<Message>& messages) noexcept {
    return std::any_of(messages.begin(), messages.end(), [](const Message& m) { return m.severity == Message::Severity::error; });
}

bool good_id(const std::string_view id) noexcept {
    if (id.empty() || id.size() > 64) return false;
    return std::all_of(id.begin(), id.end(), [](const char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

// --- reading --------------------------------------------------------------------

namespace {

// A file of more, or deeper, is no graph anybody made.
constexpr std::size_t most_nodes = 20'000;
constexpr int most_depth = 32;

class Reading {
public:
    explicit Reading(std::vector<Message>& messages) : messages_(messages) {}

    void say(std::string text, const std::string& where, const Value& at, const Message::Severity severity = Message::Severity::error) {
        messages_.push_back({.severity = severity, .text = std::move(text), .where = where, .line = at.line, .column = at.column});
    }

    [[nodiscard]] std::string string_of(const Value& v, const char* what, const std::string& where) {
        if (v.is_string()) return v.string;
        say(trf("\"%s\" is a text in quotes", what), where, v);
        return {};
    }

    void nodes(const Value& from, const std::string& path, const int depth, std::vector<Node>& out) {
        if (!from.is_array()) {
            say(tr("\"nodes\" is a list: [{ id: ..., kind: ... }]"), path, from);
            return;
        }
        if (depth > most_depth) {
            say(tr("the graphs lie too deep in one another"), path, from);
            return;
        }
        std::set<std::string> taken;
        for (const auto& item : from.items) {
            if (!item.is_object()) {
                say(tr("a node is written { id: ..., kind: ... }"), path, item);
                continue;
            }
            if (++count_ > most_nodes) {
                if (count_ == most_nodes + 1) say(tr("too many nodes"), path, item);
                return;
            }
            Node node{.line = item.line, .column = item.column};
            if (const auto* id = item.find("id")) node.id = string_of(*id, "id", path);
            if (!good_id(node.id)) {
                say(node.id.empty() ? std::string(tr("a node without an id")) : trf("\"%s\" is no id: letters a-z, figures, _ and -", node.id.c_str()), path, item);
                node.id = free_id(out, "node");
            } else if (taken.contains(node.id)) {
                say(trf("two nodes with the id \"%s\"", node.id.c_str()), path, item);
                node.id = free_id(out, node.id);
            }
            taken.insert(node.id);
            const auto own = path.empty() ? node.id : path + "/" + node.id;
            for (const auto& [name, value] : item.members) {
                if (name == "id") continue;
                if (name == "kind") node.kind = string_of(value, "kind", own);
                else if (name == "note") node.note = string_of(value, "note", own);
                else if (name == "at") node.at = point(value, own);
                else if (name == "nodes") nodes(value, own, depth + 1, node.nodes);
                else if (name == "links") links(value, own, node.links);
                else if (name == "any_at") node.any_at = point(value, own);
                else node.properties.set(name, value);
            }
            if (node.kind.empty()) say(tr("a node without a kind"), own, item);
            out.push_back(std::move(node));
        }
    }

    void links(const Value& from, const std::string& path, std::vector<Link>& out) {
        if (!from.is_array()) {
            say(tr("\"links\" is a list: [{ from: ..., to: ... }]"), path, from);
            return;
        }
        for (const auto& item : from.items) {
            if (!item.is_object()) {
                say(tr("a link is written { from: ..., to: ... }"), path, item);
                continue;
            }
            Link link{.line = item.line, .column = item.column};
            const auto end = [&](const std::string& written, std::string& node, std::string& pin) {
                const auto dot = written.find('.');
                node = written.substr(0, dot);
                if (dot != std::string::npos) pin = written.substr(dot + 1);
            };
            for (const auto& [name, value] : item.members) {
                if (name == "from") end(string_of(value, "from", path), link.from, link.from_pin);
                else if (name == "to") end(string_of(value, "to", path), link.to, link.to_pin);
                else if (name == "note") link.note = string_of(value, "note", path);
                else link.properties.set(name, value);
            }
            if (link.from.empty() || link.to.empty()) {
                say(tr("a link goes from a node to a node: { from: ..., to: ... }"), path, item);
                continue;
            }
            out.push_back(std::move(link));
        }
    }

    void parameters(const Value& from, std::vector<Parameter>& out) {
        if (!from.is_array()) {
            say(tr("\"parameters\" is a list: [{ name: ..., type: ... }]"), "", from);
            return;
        }
        for (const auto& item : from.items) {
            if (!item.is_object()) {
                say(tr("a parameter is written { name: ..., type: ... }"), "", item);
                continue;
            }
            Parameter p{.line = item.line, .column = item.column};
            const auto real = [&](const Value& value, const char* what) -> std::optional<double> {
                if (value.is_boolean()) return value.boolean ? 1.0 : 0.0;
                if (value.is_number() && std::isfinite(value.number)) return value.number;
                say(trf("\"%s\" is a number", what), p.name, value);
                return std::nullopt;
            };
            if (const auto* name = item.find("name")) p.name = string_of(*name, "name", "");
            if (!good_id(p.name) || p.name.find('-') != std::string::npos) {
                say(trf("\"%s\" is no parameter's name: letters a-z, figures and _", p.name.c_str()), "", item);
                continue;
            }
            if (std::any_of(out.begin(), out.end(), [&](const Parameter& other) { return other.name == p.name; })) {
                say(trf("two parameters named \"%s\"", p.name.c_str()), p.name, item);
                continue;
            }
            for (const auto& [name, value] : item.members) {
                if (name == "name") continue;
                if (name == "type") {
                    const auto type = parameter_type(string_of(value, "type", p.name));
                    if (type) p.type = *type;
                    else say(tr("a parameter's type is float, int, bool or trigger"), p.name, value);
                } else if (name == "default") p.otherwise = real(value, "default").value_or(0.0);
                else if (name == "min") p.min = real(value, "min");
                else if (name == "max") p.max = real(value, "max");
                else if (name == "unit") p.unit = string_of(value, "unit", p.name);
                else if (name == "label") p.label = string_of(value, "label", p.name);
                else say(trf("a parameter has no \"%s\"", name.c_str()), p.name, value, Message::Severity::warning);
            }
            if (p.min && p.max && *p.min > *p.max) {
                say(tr("\"min\" is over \"max\""), p.name, item);
                p.min = p.max = std::nullopt;
            }
            out.push_back(std::move(p));
        }
    }

    [[nodiscard]] std::optional<Point> point(const Value& value, const std::string& where) {
        if (value.is_array() && value.items.size() == 2 && value.items[0].is_number() && value.items[1].is_number() && std::isfinite(value.items[0].number)
            && std::isfinite(value.items[1].number))
            return Point{static_cast<float>(value.items[0].number), static_cast<float>(value.items[1].number)};
        say(tr("\"at\" is a place on the canvas: [0, 0]"), where, value, Message::Severity::warning);
        return std::nullopt;
    }

private:
    std::vector<Message>& messages_;
    std::size_t count_ = 0;
};

} // namespace

std::optional<Document> read(const std::string_view text, std::vector<Message>& messages) {
    const auto parsed = json5::parse(text);
    if (!parsed.ok()) {
        messages.push_back({.text = parsed.error});
        return std::nullopt;
    }
    Reading in(messages);
    const auto& root = *parsed.value;
    if (!root.is_object()) {
        in.say(tr("a graph's file is { version: 1, kind: ..., nodes: [...] }"), "", root);
        return std::nullopt;
    }
    const auto* version = root.find("version");
    if (version && version->is_number() && version->number > document_version) {
        in.say(trf("a graph of version %d: this openRTS reads up to %d", static_cast<int>((std::min)(version->number, 1e6)), document_version), "", *version);
        return std::nullopt;
    }
    if (!version || !version->is_number()) in.say(tr("no \"version\": taken for 1"), "", root, Message::Severity::warning);
    Document out;
    for (const auto& [name, value] : root.members) {
        if (name == "version") continue;
        if (name == "kind") out.kind = in.string_of(value, "kind", "");
        else if (name == "label") out.label = in.string_of(value, "label", "");
        else if (name == "parameters") in.parameters(value, out.parameters);
        else if (name == "nodes") in.nodes(value, "", 0, out.nodes);
        else if (name == "links") in.links(value, "", out.links);
        else if (name == "any_at") out.any_at = in.point(value, "");
        else out.properties.set(name, value);
    }
    return out;
}

// --- writing --------------------------------------------------------------------

namespace {

[[nodiscard]] std::string value_text(const Value& value) { return json5::write(value); }
[[nodiscard]] std::string point_text(const Point& p) { return "[" + json5::number(p.x, true) + ", " + json5::number(p.y, true) + "]"; }

void write_links(const std::vector<Link>& links, const std::string& indent, std::string& out);

void write_nodes(const std::vector<Node>& nodes, const std::string& indent, std::string& out) {
    out += "nodes: [\n";
    for (const auto& node : nodes) {
        out += indent + "  { id: " + json5::quote(node.id) + ", kind: " + json5::quote(node.kind);
        if (node.at) out += ", at: " + point_text(*node.at);
        if (!node.note.empty()) out += ", note: " + json5::quote(node.note);
        for (const auto& p : node.properties.all()) out += ", " + json5::key(p.name) + ": " + value_text(p.value);
        if (node.any_at) out += ", any_at: " + point_text(*node.any_at);
        if (!node.nodes.empty()) {
            out += ",\n" + indent + "    ";
            write_nodes(node.nodes, indent + "    ", out);
        }
        if (!node.links.empty()) {
            out += ",\n" + indent + "    ";
            write_links(node.links, indent + "    ", out);
        }
        out += " },\n";
    }
    out += indent + "]";
}

void write_links(const std::vector<Link>& links, const std::string& indent, std::string& out) {
    out += "links: [\n";
    for (const auto& link : links) {
        const auto end = [](const std::string& node, const std::string& pin) { return json5::quote(pin.empty() ? node : node + "." + pin); };
        out += indent + "  { from: " + end(link.from, link.from_pin) + ", to: " + end(link.to, link.to_pin);
        if (!link.note.empty()) out += ", note: " + json5::quote(link.note);
        for (const auto& p : link.properties.all()) out += ", " + json5::key(p.name) + ": " + value_text(p.value);
        out += " },\n";
    }
    out += indent + "]";
}

} // namespace

std::string write(const Document& document) {
    std::string out = "{\n  version: " + std::to_string(document_version) + ",\n  kind: " + json5::quote(document.kind) + ",\n";
    if (!document.label.empty()) out += "  label: " + json5::quote(document.label) + ",\n";
    if (!document.parameters.empty()) {
        out += "  parameters: [\n";
        for (const auto& p : document.parameters) {
            out += "    { name: " + json5::quote(p.name) + ", type: " + json5::quote(name_of(p.type));
            if (p.type == ParameterType::boolean) {
                if (p.otherwise != 0.0) out += ", default: true";
            } else if (p.type != ParameterType::trigger) {
                out += ", default: " + json5::number(p.otherwise);
            }
            if (p.min) out += ", min: " + json5::number(*p.min);
            if (p.max) out += ", max: " + json5::number(*p.max);
            if (!p.unit.empty()) out += ", unit: " + json5::quote(p.unit);
            if (!p.label.empty()) out += ", label: " + json5::quote(p.label);
            out += " },\n";
        }
        out += "  ],\n";
    }
    for (const auto& p : document.properties.all()) {
        // A list of structures one a line, as the nodes.
        if (p.value.is_array() && !p.value.items.empty() && p.value.items.front().is_object()) {
            out += "  " + json5::key(p.name) + ": [\n";
            for (const auto& item : p.value.items) out += "    " + value_text(item) + ",\n";
            out += "  ],\n";
        } else {
            out += "  " + json5::key(p.name) + ": " + value_text(p.value) + ",\n";
        }
    }
    if (document.any_at) out += "  any_at: " + point_text(*document.any_at) + ",\n";
    out += "  ";
    write_nodes(document.nodes, "  ", out);
    out += ",\n";
    if (!document.links.empty()) {
        out += "  ";
        write_links(document.links, "  ", out);
        out += ",\n";
    }
    return out + "}\n";
}

bool has_comments(const std::string_view text) noexcept {
    char quote = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quote) {
            if (c == '\\') ++i;
            else if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '/' && i + 1 < text.size() && (text[i + 1] == '/' || text[i + 1] == '*')) {
            return true;
        }
    }
    return false;
}

// --- finding and editing ----------------------------------------------------------

namespace {

// The first part of a path, and the rest.
[[nodiscard]] std::pair<std::string_view, std::string_view> step(const std::string_view path) noexcept {
    const auto slash = path.find('/');
    return slash == std::string_view::npos ? std::pair{path, std::string_view{}} : std::pair{path.substr(0, slash), path.substr(slash + 1)};
}

template <class Nodes>
[[nodiscard]] auto find_in(Nodes& nodes, std::string_view path) noexcept -> decltype(&nodes.front()) {
    const auto [first, rest] = step(path);
    for (auto& node : nodes) {
        if (node.id != first) continue;
        return rest.empty() ? &node : find_in(node.nodes, rest);
    }
    return nullptr;
}

} // namespace

const Node* find(const Document& document, const std::string_view path) noexcept { return find_in(document.nodes, path); }
Node* find(Document& document, const std::string_view path) noexcept { return find_in(document.nodes, path); }

Graph graph_in(Document& document, const std::string_view path) noexcept {
    if (path.empty()) return {&document.nodes, &document.links, &document.any_at};
    auto* node = find(document, path);
    return node ? Graph{&node->nodes, &node->links, &node->any_at} : Graph{};
}

std::string free_id(const std::vector<Node>& nodes, const std::string_view wanted) {
    const auto taken = [&](const std::string_view id) { return std::any_of(nodes.begin(), nodes.end(), [&](const Node& n) { return n.id == id; }); };
    std::string id(wanted.empty() ? "node" : wanted);
    if (!taken(id)) return id;
    // "walk2" taken: walk3, not walk22.
    std::string stem = id;
    while (stem.size() > 1 && stem.back() >= '0' && stem.back() <= '9') stem.pop_back();
    for (std::size_t n = 2;; ++n)
        if (id = stem + std::to_string(n); !taken(id)) return id;
}

namespace {

[[nodiscard]] std::pair<std::string_view, std::string_view> parent_and_id(const std::string_view path) noexcept {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? std::pair{std::string_view{}, path} : std::pair{path.substr(0, slash), path.substr(slash + 1)};
}

} // namespace

bool rename(Document& document, const std::string_view path, const std::string_view id) {
    const auto [outer, old] = parent_and_id(path);
    const auto graph = graph_in(document, outer);
    if (!graph || !good_id(id)) return false;
    const auto it = std::find_if(graph.nodes->begin(), graph.nodes->end(), [&](const Node& n) { return n.id == old; });
    if (it == graph.nodes->end()) return false;
    if (id == old) return true;
    if (std::any_of(graph.nodes->begin(), graph.nodes->end(), [&](const Node& n) { return n.id == id; })) return false;
    for (auto& link : *graph.links) {
        if (link.from == old) link.from = std::string(id);
        if (link.to == old) link.to = std::string(id);
    }
    it->id = std::string(id);
    return true;
}

bool erase(Document& document, const std::string_view path) {
    const auto [outer, id] = parent_and_id(path);
    const auto graph = graph_in(document, outer);
    if (!graph) return false;
    if (std::erase_if(*graph.nodes, [&](const Node& n) { return n.id == id; }) == 0) return false;
    std::erase_if(*graph.links, [&](const Link& link) { return link.from == id || link.to == id; });
    return true;
}

} // namespace openrts::graph
