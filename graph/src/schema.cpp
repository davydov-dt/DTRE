// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/graph/schema.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>

#include <openrts/graph/condition.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::graph {

namespace json5 = core::json5;
using ui::tr;
using ui::trf;

const NodeKind* Schema::node(const std::string_view name) const noexcept {
    for (const auto& one : nodes)
        if (one.name == name) return &one;
    return nullptr;
}

const PropertyType* property_type(const NodeKind& kind, const NodeKind& outer, const std::string_view name) noexcept {
    for (const auto& p : kind.properties)
        if (p.name == name) return &p;
    for (const auto& p : outer.child_properties)
        if (p.name == name) return &p;
    return nullptr;
}

namespace {

[[nodiscard]] const PropertyType* named(const std::vector<PropertyType>& types, const std::string_view name) noexcept {
    for (const auto& p : types)
        if (p.name == name) return &p;
    return nullptr;
}

[[nodiscard]] std::string names_of(const std::vector<std::string>& names) {
    std::string out;
    for (const auto& name : names) out += (out.empty() ? "" : ", ") + name;
    return out;
}

class Checking {
public:
    Checking(const Document& document, const Schema& schema) : document_(document), schema_(schema) {}

    std::vector<Message> run() {
        if (document_.kind != schema_.kind)
            say({}, 0, 0, trf("a graph of the kind \"%s\", not \"%s\"", document_.kind.c_str(), schema_.kind.c_str()));
        for (const auto& p : document_.parameters) {
            if (std::find(schema_.parameters.begin(), schema_.parameters.end(), p.type) == schema_.parameters.end())
                say(p.name, p.line, p.column, trf("a graph of this kind has no parameters of the type %s", std::string(name_of(p.type)).c_str()));
        }
        properties(document_.properties, {&schema_.properties}, "", 0, 0, nullptr);
        inside(schema_.top, document_.nodes, document_.links, "", 0, 0);
        return std::move(messages_);
    }

private:
    void say(std::string where, const int line, const int column, std::string text, const Message::Severity severity = Message::Severity::error) {
        messages_.push_back({.severity = severity, .text = std::move(text), .where = std::move(where), .line = line, .column = column});
    }

    // `siblings`: the graph the node with these properties holds, for the
    // properties that name one of its nodes.
    void properties(const Properties& have, const std::vector<const std::vector<PropertyType>*>& types, const std::string& where, const int line, const int column,
                    const std::vector<Node>* siblings) {
        for (const auto& property : have.all()) {
            const PropertyType* type = nullptr;
            for (const auto* list : types)
                if (!type) type = named(*list, property.name);
            const int l = property.value.line ? property.value.line : line;
            const int c = property.value.line ? property.value.column : column;
            if (!type) {
                say(where, l, c, trf("no property \"%s\" here: it does nothing", property.name.c_str()), Message::Severity::warning);
                continue;
            }
            value(property.value, *type, where, l, c, siblings);
        }
        for (const auto* list : types)
            for (const auto& type : *list)
                if (type.required && !have.find(type.name)) say(where, line, column, trf("\"%s\" is missing", called(type).c_str()));
    }

    // A property as the editor shows it, and as the file has it: "Clip (clip)".
    [[nodiscard]] static std::string called(const PropertyType& type) {
        const std::string label = type.label.empty() ? std::string() : std::string(tr(type.label.c_str()));
        return label.empty() || label == type.name ? type.name : label + " (" + type.name + ")";
    }

    void value(const Value& v, const PropertyType& type, const std::string& where, const int line, const int column, const std::vector<Node>* siblings) {
        const auto wrong = [&](std::string text) { say(where, line, column, std::move(text)); };
        const auto shown = called(type);
        const auto* name = shown.c_str();
        const auto parameter = [&](const std::vector<ParameterType>& types) {
            const auto* p = document_.parameter(v.string);
            if (!p) return wrong(trf("%s: the graph has no parameter \"%s\"", name, v.string.c_str()));
            if (!types.empty() && std::find(types.begin(), types.end(), p->type) == types.end())
                wrong(trf("%s: the parameter \"%s\" is of the type %s", name, v.string.c_str(), std::string(name_of(p->type)).c_str()));
        };
        switch (type.kind) {
        case PropertyKind::boolean:
            if (!v.is_boolean()) wrong(trf("%s: true or false", name));
            return;
        case PropertyKind::integer:
        case PropertyKind::real:
            if (type.or_parameter && v.is_string()) return parameter(type.parameters.empty() ? std::vector{ParameterType::real, ParameterType::integer} : type.parameters);
            if (!v.is_number() || !std::isfinite(v.number) || (type.kind == PropertyKind::integer && v.number != std::floor(v.number))) {
                wrong(trf(type.kind == PropertyKind::integer ? "%s: a whole number" : "%s: a number", name));
            } else if ((type.min && v.number < *type.min) || (type.max && v.number > *type.max)) {
                if (type.min && type.max) wrong(trf("%s: from %g to %g", name, *type.min, *type.max));
                else if (type.min) wrong(trf("%s: not below %g", name, *type.min));
                else wrong(trf("%s: not above %g", name, *type.max));
            }
            return;
        case PropertyKind::text:
            if (!v.is_string()) wrong(trf("%s: a text in quotes", name));
            return;
        case PropertyKind::reference:
            if (!v.is_string()) wrong(trf("%s: a name in quotes", name));
            else if (v.string.empty()) wrong(trf("%s: not chosen", name));
            return;
        case PropertyKind::choice: {
            std::vector<std::string> names;
            for (const auto& [choice, label] : type.choices) {
                if (v.is_string() && v.string == choice) return;
                names.push_back(choice);
            }
            wrong(trf("%s: one of %s", name, names_of(names).c_str()));
            return;
        }
        case PropertyKind::point:
            if (!v.is_array() || v.items.size() != 2 || !v.items[0].is_number() || !v.items[1].is_number() || !std::isfinite(v.items[0].number) || !std::isfinite(v.items[1].number))
                wrong(trf("%s: two numbers, [0, 0]", name));
            return;
        case PropertyKind::texts:
            if (!v.is_array() || std::any_of(v.items.begin(), v.items.end(), [](const Value& x) { return !x.is_string(); }))
                wrong(trf("%s: a list of texts, [\"...\"]", name));
            return;
        case PropertyKind::parameter:
            if (!v.is_string()) return wrong(trf("%s: a parameter's name in quotes", name));
            return parameter(type.parameters);
        case PropertyKind::node:
            if (!v.is_string()) return wrong(trf("%s: a node's id in quotes", name));
            if (!siblings || std::none_of(siblings->begin(), siblings->end(), [&](const Node& n) { return n.id == v.string; }))
                wrong(trf("%s: no node \"%s\" in it", name, v.string.c_str()));
            return;
        case PropertyKind::entry: {
            if (!v.is_string()) return wrong(trf("%s: a name in quotes", name));
            if (const auto* list = document_.properties.find(type.refers); list && list->is_array())
                for (const auto& record : list->items)
                    if (const auto* own = record.is_object() ? record.find("name") : nullptr; own && own->is_string() && own->string == v.string) return;
            wrong(trf("%s: \"%s\" is not in the graph's \"%s\"", name, v.string.c_str(), type.refers.c_str()));
            return;
        }
        case PropertyKind::conditions: {
            if (!v.is_array()) return wrong(trf("%s: a list of conditions, [\"speed > 0.2\"]", name));
            for (const auto& item : v.items) {
                const int l = item.line ? item.line : line;
                const int c = item.line ? item.column : column;
                std::string error;
                const auto condition = item.is_string() ? read_condition(item.string, error) : std::nullopt;
                if (!condition) {
                    say(where, l, c, item.is_string() ? error : trf("%s: a list of conditions, [\"speed > 0.2\"]", name));
                    continue;
                }
                const auto* p = document_.parameter(condition->parameter);
                if (!p) {
                    say(where, l, c, trf("%s: the graph has no parameter \"%s\"", name, condition->parameter.c_str()));
                } else if ((p->type == ParameterType::real || p->type == ParameterType::integer) && (condition->is == Comparison::is_set || condition->is == Comparison::not_set)) {
                    say(where, l, c, trf("%s: compare the parameter \"%s\" with a number", name, condition->parameter.c_str()));
                } else if (p->type == ParameterType::trigger && condition->is != Comparison::is_set) {
                    say(where, l, c, trf("%s: the trigger \"%s\" is written by its name alone", name, condition->parameter.c_str()));
                }
            }
            return;
        }
        case PropertyKind::records: {
            if (!v.is_array()) return wrong(trf("%s: a list of { ... }", name));
            std::set<std::string> taken;
            for (const auto& item : v.items) {
                const int l = item.line ? item.line : line;
                const int c = item.line ? item.column : column;
                if (!item.is_object()) {
                    say(where, l, c, trf("%s: a list of { ... }", name));
                    continue;
                }
                Properties fields;
                for (const auto& [field, inner] : item.members) fields.set(field, inner);
                auto own = type.name;
                if (const auto id = fields.text_or("name", ""); !id.empty()) {
                    own += " " + id;
                    if (!taken.insert(id).second) say(where, l, c, trf("two entries named \"%s\" in \"%s\"", id.c_str(), name));
                }
                properties(fields, {&type.fields}, where.empty() ? own : where + ": " + own, l, c, siblings);
            }
            return;
        }
        }
    }

    void inside(const NodeKind& outer, const std::vector<Node>& nodes, const std::vector<Link>& links, const std::string& path, const int line, const int column) {
        if (nodes.size() < outer.least) {
            say(path, line, column, outer.least == 1 ? std::string(tr("there is no node in it")) : trf("it takes at least %d nodes", static_cast<int>(outer.least)));
        }
        for (const auto& node : nodes) {
            const auto own = path.empty() ? node.id : path + "/" + node.id;
            const auto* kind = schema_.node(node.kind);
            if (!kind) {
                // Said already for a node without one.
                if (!node.kind.empty()) say(own, node.line, node.column, trf("there is no node of the kind \"%s\"", node.kind.c_str()));
                continue;
            }
            if (std::find(outer.contains.begin(), outer.contains.end(), node.kind) == outer.contains.end()) {
                say(own, node.line, node.column, trf("a node of the kind \"%s\" may not be here: %s", node.kind.c_str(), names_of(outer.contains).c_str()));
                continue;
            }
            properties(node.properties, {&kind->properties, &outer.child_properties}, own, node.line, node.column, &node.nodes);
            if (kind->contains.empty()) {
                if (!node.nodes.empty()) say(own, node.line, node.column, tr("nothing lies inside a node of this kind"), Message::Severity::warning);
            } else {
                inside(*kind, node.nodes, node.links, own, node.line, node.column);
            }
        }
        if (links.empty()) return;
        if (!outer.links) {
            say(path, links.front().line, links.front().column, tr("the nodes here are not linked: the links do nothing"), Message::Severity::warning);
            return;
        }
        std::set<std::string> taken;
        for (const auto& link : links) link_between(link, *outer.links, nodes, path, taken);
    }

    void link_between(const Link& link, const LinkKind& kind, const std::vector<Node>& nodes, const std::string& path, std::set<std::string>& taken) {
        const auto shown = [](const std::string& node, const std::string& pin) { return pin.empty() ? node : node + "." + pin; };
        const auto where = (path.empty() ? "" : path + ": ") + shown(link.from, link.from_pin) + " -> " + shown(link.to, link.to_pin);
        const auto end = [&](const std::string& id) -> const Node* {
            const auto it = std::find_if(nodes.begin(), nodes.end(), [&](const Node& n) { return n.id == id; });
            return it == nodes.end() ? nullptr : &*it;
        };
        const auto* from = end(link.from);
        const auto* to = end(link.to);
        const bool any = link.from == any_node;
        if (any && !kind.from_any) say(where, link.line, link.column, tr("a link from \"*\" may not be here"));
        if (!from && !any) say(where, link.line, link.column, trf("there is no node \"%s\" here", link.from.c_str()));
        if (!to) say(where, link.line, link.column, trf("there is no node \"%s\" here", link.to.c_str()));
        if (from && from == to && !kind.to_itself) say(where, link.line, link.column, tr("a link from a node to itself"));
        if (kind.pins) {
            const auto pin = [&](const Node* node, const std::string& name, const bool input) -> const Pin* {
                const auto* node_kind = node ? schema_.node(node->kind) : nullptr;
                if (!node_kind) return nullptr;
                for (const auto& p : node_kind->pins)
                    if (p.name == name && p.input == input) return &p;
                say(where, link.line, link.column, trf("the node \"%s\" has no pin \"%s\" there", node->id.c_str(), name.c_str()));
                return nullptr;
            };
            const auto* out = pin(from, link.from_pin, false);
            const auto* in = pin(to, link.to_pin, true);
            if (out && in && !out->type.empty() && !in->type.empty() && out->type != in->type)
                say(where, link.line, link.column, trf("pins of different types: %s and %s", out->type.c_str(), in->type.c_str()));
            if (in && !in->many && !taken.insert(shown(link.to, link.to_pin)).second) say(where, link.line, link.column, tr("only one link may come to this pin"));
        } else if (!link.from_pin.empty() || !link.to_pin.empty()) {
            say(where, link.line, link.column, tr("the nodes here have no pins"));
        }
        properties(link.properties, {&kind.properties}, where, link.line, link.column, nullptr);
    }

    const Document& document_;
    const Schema& schema_;
    std::vector<Message> messages_;
};

// Each value of a document with its type, in the whole of it.
void each_value(Properties& have, const std::vector<PropertyType>& types, const std::function<void(Value&, const PropertyType&)>& f) {
    for (const auto& type : types) {
        const auto* found = have.find(type.name);
        if (!found) continue;
        Value value = *found;
        if (type.kind == PropertyKind::records) {
            for (auto& item : value.items) {
                Properties fields;
                for (const auto& [field, inner] : item.members) fields.set(field, inner);
                each_value(fields, type.fields, f);
                item.members.clear();
                for (const auto& field : fields.all()) item.members.emplace_back(field.name, field.value);
            }
        }
        f(value, type);
        have.set(type.name, std::move(value));
    }
}

void each_value(const Schema& schema, const NodeKind& outer, std::vector<Node>& nodes, std::vector<Link>& links, const std::function<void(Value&, const PropertyType&)>& f) {
    for (auto& node : nodes) {
        const auto* kind = schema.node(node.kind);
        if (!kind) continue;
        each_value(node.properties, kind->properties, f);
        each_value(node.properties, outer.child_properties, f);
        each_value(schema, *kind, node.nodes, node.links, f);
    }
    if (outer.links)
        for (auto& link : links) each_value(link.properties, outer.links->properties, f);
}

} // namespace

std::vector<Message> check(const Document& document, const Schema& schema) { return Checking(document, schema).run(); }

bool rename_node(Document& document, const Schema& schema, const std::string_view path, const std::string_view id) {
    const auto slash = path.rfind('/');
    const std::string old(slash == std::string_view::npos ? path : path.substr(slash + 1));
    const std::string outer(slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash));
    if (!rename(document, path, id)) return false;
    // The outer node's properties that name one of its own.
    if (auto* node = outer.empty() ? nullptr : find(document, outer)) {
        if (const auto* kind = schema.node(node->kind))
            each_value(node->properties, kind->properties, [&](Value& value, const PropertyType& type) {
                if (type.kind == PropertyKind::node && value.string == old) value.string = std::string(id);
            });
    }
    return true;
}

bool rename_parameter(Document& document, const Schema& schema, const std::string_view from, const std::string_view to) {
    if (!good_id(to) || to.find('-') != std::string_view::npos || (from != to && document.parameter(to))) return false;
    const auto it = std::find_if(document.parameters.begin(), document.parameters.end(), [&](const Parameter& p) { return p.name == from; });
    if (it == document.parameters.end()) return false;
    it->name = std::string(to);
    each_property(document, schema, [&](Value& value, const PropertyType& type) {
        if (type.kind == PropertyKind::parameter || (type.or_parameter && value.is_string())) {
            if (value.string == from) value.string = std::string(to);
        } else if (type.kind == PropertyKind::conditions) {
            for (auto& item : value.items) {
                std::string error;
                auto condition = item.is_string() ? read_condition(item.string, error) : std::nullopt;
                if (!condition || condition->parameter != from) continue;
                condition->parameter = std::string(to);
                item.string = write_condition(*condition);
            }
        }
    });
    return true;
}

std::size_t uses_of_parameter(const Document& document, const Schema& schema, const std::string_view name) {
    std::size_t uses = 0;
    auto copy = document;
    each_property(copy, schema, [&](const Value& value, const PropertyType& type) {
        if (type.kind == PropertyKind::parameter || (type.or_parameter && value.is_string())) {
            if (value.string == name) ++uses;
        } else if (type.kind == PropertyKind::conditions) {
            for (const auto& item : value.items) {
                std::string error;
                const auto condition = item.is_string() ? read_condition(item.string, error) : std::nullopt;
                if (condition && condition->parameter == name) ++uses;
            }
        }
    });
    return uses;
}

bool rename_entry(Document& document, const Schema& schema, const std::string_view list, const std::string_view from, const std::string_view to) {
    const auto* found = document.properties.find(list);
    if (!found || !found->is_array() || to.empty()) return false;
    auto records = *found;
    Value* own = nullptr;
    for (auto& record : records.items)
        for (auto& [field, value] : record.members) {
            if (field != "name" || !value.is_string()) continue;
            if (value.string == to && from != to) return false;
            if (value.string == from && !own) own = &value;
        }
    if (!own) return false;
    own->string = std::string(to);
    document.properties.set(list, std::move(records));
    each_property(document, schema, [&](Value& value, const PropertyType& type) {
        if (type.kind == PropertyKind::entry && type.refers == list && value.string == from) value.string = std::string(to);
    });
    return true;
}

std::size_t uses_of_entry(const Document& document, const Schema& schema, const std::string_view list, const std::string_view name) {
    std::size_t uses = 0;
    auto copy = document;
    each_property(copy, schema, [&](const Value& value, const PropertyType& type) {
        if (type.kind == PropertyKind::entry && type.refers == list && value.string == name) ++uses;
    });
    return uses;
}

void each_property(Document& document, const Schema& schema, const std::function<void(Value&, const PropertyType&)>& f) {
    each_value(document.properties, schema.properties, f);
    each_value(schema, schema.top, document.nodes, document.links, f);
}

Node make_node(const Schema& schema, const std::string_view kind, std::string id, const Point at) {
    Node node{.id = std::move(id), .kind = std::string(kind), .at = at};
    const auto* type = schema.node(kind);
    if (!type) return node;
    for (const auto& p : type->properties)
        if (p.required && p.otherwise.kind != json5::Kind::null) node.properties.set(p.name, p.otherwise);
    return node;
}

} // namespace openrts::graph
