// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/graph/editing.hpp>

#include <algorithm>
#include <cmath>
#include <set>

#include <openrts/graph/condition.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::graph {

namespace json5 = core::json5;
using ui::tr;
using ui::trf;

namespace {

// What a copied text says of where it was copied from: the kind of the node
// it was in (its own child properties are taken off elsewhere).
constexpr std::string_view copied_inside = "copied_inside";

[[nodiscard]] const std::vector<Node>& nodes_in(const Document& document, const std::string& path) noexcept {
    if (path.empty()) return document.nodes;
    const auto* node = find(document, path);
    static const std::vector<Node> none;
    return node ? node->nodes : none;
}

[[nodiscard]] const std::vector<Link>& links_in(const Document& document, const std::string& path) noexcept {
    if (path.empty()) return document.links;
    const auto* node = find(document, path);
    static const std::vector<Link> none;
    return node ? node->links : none;
}

[[nodiscard]] const NodeKind& kind_in(const Schema& schema, const Document& document, const std::string& path) noexcept {
    if (path.empty()) return schema.top;
    const auto* node = find(document, path);
    const auto* kind = node ? schema.node(node->kind) : nullptr;
    return kind ? *kind : schema.top;
}

[[nodiscard]] bool is_in(const std::vector<std::string>& list, const std::string_view name) noexcept { return std::find(list.begin(), list.end(), name) != list.end(); }

[[nodiscard]] const PropertyType* named(const std::vector<PropertyType>& types, const std::string_view name) noexcept {
    for (const auto& p : types)
        if (p.name == name) return &p;
    return nullptr;
}

} // namespace

bool Choice::has(const std::string_view node) const noexcept { return is_in(nodes, node); }
bool Choice::has(const std::size_t link) const noexcept { return std::find(links.begin(), links.end(), link) != links.end(); }

std::string value_words(const PropertyType& type, const Value& value) {
    const auto unit = type.unit.empty() ? std::string() : std::string(" ") + tr(type.unit.c_str());
    switch (value.kind) {
    case json5::Kind::null: return {};
    case json5::Kind::boolean: return value.boolean ? tr("yes") : tr("no");
    case json5::Kind::number: return json5::number(std::round(value.number * 1000.0) / 1000.0) + unit;
    case json5::Kind::string:
        if (type.kind == PropertyKind::choice)
            for (const auto& [name, label] : type.choices)
                if (name == value.string) return tr(label.c_str());
        return value.string;
    case json5::Kind::array: {
        std::string out;
        for (const auto& item : value.items) {
            if (!out.empty()) out += ", ";
            if (item.is_string()) out += item.string;
            else if (item.is_number()) out += json5::number(std::round(item.number * 1000.0) / 1000.0);
            else if (const auto* name = item.find("name"); name && name->is_string()) out += name->string;
        }
        return out;
    }
    case json5::Kind::object: return "{...}";
    }
    return {};
}

// --- places ------------------------------------------------------------------------

Place place_of(const Document& document, const std::string_view where) {
    Place place;
    if (where.empty()) return place;
    // "body: stand -> walk", "body: stand.out -> walk.in", "stand -> walk".
    if (const auto arrow = where.find(" -> "); arrow != std::string_view::npos) {
        const auto colon = where.rfind(": ", arrow);
        const auto from = where.substr(colon == std::string_view::npos ? 0 : colon + 2, arrow - (colon == std::string_view::npos ? 0 : colon + 2));
        auto to = where.substr(arrow + 4);
        // (A property's place after it: "... -> walk: when".)
        if (const auto rest = to.find(": "); rest != std::string_view::npos) to = to.substr(0, rest);
        if (colon != std::string_view::npos) place.inside = std::string(where.substr(0, colon));
        const auto shown = [](const std::string& node, const std::string& pin) { return pin.empty() ? node : node + "." + pin; };
        const auto& links = links_in(document, place.inside);
        for (std::size_t i = 0; i < links.size(); ++i)
            if (shown(links[i].from, links[i].from_pin) == from && shown(links[i].to, links[i].to_pin) == to) {
                place.link = i;
                break;
            }
        return place;
    }
    auto path = where.substr(0, where.find(": ")); // a record's inside a node
    if (find(document, path)) {
        const auto slash = path.rfind('/');
        if (slash != std::string_view::npos) place.inside = std::string(path.substr(0, slash));
        place.node = std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
    } else if (document.parameter(path)) {
        place.parameter = std::string(path);
    }
    return place;
}

std::vector<Found> search(const Document& document, const Schema& schema, const std::string_view text) {
    std::vector<Found> out;
    const auto wanted = ui::search_form(text);
    if (wanted.empty()) return out;
    const auto fits = [&](const std::string_view name) { return !name.empty() && ui::search_form(name).find(wanted) != std::string::npos; };
    for (const auto& p : document.parameters)
        if (fits(p.name) || fits(p.label)) out.push_back({.place = {.inside = {}, .node = {}, .link = {}, .parameter = p.name}, .name = p.name, .words = p.label.empty() ? tr("a parameter") : p.label});
    const auto inside = [&](const auto& self, const std::vector<Node>& nodes, const NodeKind& outer, const std::string& path) -> void {
        for (const auto& node : nodes) {
            const auto own = path.empty() ? node.id : path + "/" + node.id;
            const auto* kind = schema.node(node.kind);
            const std::string label = kind ? tr(kind->label.c_str()) : node.kind;
            std::string words;
            if (fits(node.id)) words = label;
            else if (fits(node.note)) words = node.note;
            else if (fits(label) || fits(node.kind)) words = label;
            else
                for (const auto& p : node.properties.all()) {
                    const auto* type = kind ? property_type(*kind, outer, p.name) : nullptr;
                    const auto value = type ? value_words(*type, p.value) : json5::write(p.value);
                    if (p.value.is_number() || p.value.is_boolean() || !fits(value)) continue;
                    words = (type && !type->label.empty() ? std::string(tr(type->label.c_str())) : p.name) + ": " + value;
                    break;
                }
            if (!words.empty()) out.push_back({.place = {.inside = path, .node = node.id}, .name = own, .words = std::move(words)});
            if (kind && !node.nodes.empty()) self(self, node.nodes, *kind, own);
        }
    };
    inside(inside, document.nodes, schema.top, "");
    // Those whose very name it is before the others.
    std::stable_partition(out.begin(), out.end(), [&](const Found& f) { return fits(f.place.node.empty() ? f.place.parameter : f.place.node); });
    return out;
}

// --- the state ------------------------------------------------------------------------

Editing::Editing(const Schema& schema, Document document) : schema_(&schema) {
    own_ = std::make_shared<Document>(std::move(document));
    now_.document = own_;
}

Document& Editing::writable() {
    // Somebody has it (the state before this step, the undo): a copy.
    if (!own_ || own_ != now_.document || now_.document.use_count() > 2) {
        own_ = std::make_shared<Document>(*now_.document);
        now_.document = own_;
    }
    ++revision_;
    changed_ = true;
    return *own_;
}

Graph Editing::here() noexcept { return graph_in(writable(), now_.inside); }

void Editing::put(const State& state) {
    now_ = state;
    own_.reset();
    ++revision_;
}

void Editing::replace(Document document, const std::string& name) {
    begin(name);
    own_ = std::make_shared<Document>(std::move(document));
    now_.document = own_;
    changed_ = true;
    ++revision_;
    // As near to where it was as the new one lets.
    while (!now_.inside.empty()) {
        const auto* node = find(*now_.document, now_.inside);
        const auto* kind = node ? schema_->node(node->kind) : nullptr;
        if (kind && !kind->contains.empty()) break;
        const auto slash = now_.inside.rfind('/');
        now_.inside = slash == std::string::npos ? std::string() : now_.inside.substr(0, slash);
        now_.choice = {};
    }
    keep_choice();
    end();
}

void Editing::begin(std::string name) {
    if (depth_++ > 0) return;
    before_ = now_;
    changed_ = false;
    name_ = std::move(name);
}

void Editing::end() {
    if (depth_ == 0 || --depth_ > 0) return;
    if (changed_ && step_) step_(name_, before_, now_);
    before_ = {};
    changed_ = false;
}

void Editing::cancel() {
    if (depth_ == 0) return;
    depth_ = 0;
    if (changed_) put(before_);
    before_ = {};
    changed_ = false;
}

std::string Editing::together(const std::string& name, const std::function<std::string()>& work) {
    // (Inside another gesture it cannot be taken back alone.)
    const bool own = depth_ == 0;
    begin(name);
    auto error = work();
    if (!error.empty() && own) cancel();
    else end();
    return error;
}

namespace {

// A command's step, closed however it ends.
class Gesture {
public:
    Gesture(Editing& editing, std::string name) : editing_(editing) { editing_.begin(std::move(name)); }
    ~Gesture() { editing_.end(); }
    Gesture(const Gesture&) = delete;
    Gesture& operator=(const Gesture&) = delete;

private:
    Editing& editing_;
};

} // namespace

// --- where it is -----------------------------------------------------------------------

const NodeKind& Editing::outer() const noexcept { return kind_in(*schema_, *now_.document, now_.inside); }
const std::vector<Node>& Editing::nodes() const noexcept { return nodes_in(*now_.document, now_.inside); }
const std::vector<Link>& Editing::links() const noexcept { return links_in(*now_.document, now_.inside); }

const Node* Editing::node(const std::string_view id) const noexcept {
    for (const auto& n : nodes())
        if (n.id == id) return &n;
    return nullptr;
}

CanvasGraph Editing::canvas() const {
    const auto* node = outer_node();
    return {.schema = schema_, .outer = &outer(), .nodes = &nodes(), .links = &links(), .any_at = node ? node->any_at : now_.document->any_at};
}

bool Editing::enter(const std::string_view path) {
    if (!path.empty()) {
        const auto* node = find(*now_.document, path);
        const auto* kind = node ? schema_->node(node->kind) : nullptr;
        if (!kind || kind->contains.empty()) return false;
    }
    if (now_.inside == path) return true;
    now_.inside = std::string(path);
    now_.choice = {};
    return true;
}

void Editing::leave() {
    if (now_.inside.empty()) return;
    const auto slash = now_.inside.rfind('/');
    const auto id = slash == std::string::npos ? now_.inside : now_.inside.substr(slash + 1);
    now_.inside = slash == std::string::npos ? std::string() : now_.inside.substr(0, slash);
    now_.choice = {.nodes = {id}, .links = {}};
}

void Editing::go(const Place& place) {
    if (!enter(place.inside)) return;
    Choice choice;
    if (!place.node.empty()) choice.nodes.push_back(place.node);
    if (place.link) choice.links.push_back(*place.link);
    choice.any = place.any;
    choose(std::move(choice));
}

void Editing::choose(Choice choice) {
    now_.choice = std::move(choice);
    keep_choice();
}

void Editing::keep_choice() {
    std::erase_if(now_.choice.nodes, [&](const std::string& id) { return !node(id); });
    const auto count = links().size();
    std::erase_if(now_.choice.links, [&](const std::size_t i) { return i >= count; });
    const auto& kind = outer();
    now_.choice.any = now_.choice.any && kind.links && kind.links->from_any;
}

void Editing::choose_all() {
    Choice all;
    for (const auto& n : nodes()) all.nodes.push_back(n.id);
    for (std::size_t i = 0; i < links().size(); ++i) all.links.push_back(i);
    choose(std::move(all));
}

std::vector<Owner> Editing::owners() const {
    std::vector<Owner> out;
    const auto& choice = now_.choice;
    if (!choice.nodes.empty()) {
        const auto* first = node(choice.nodes.front());
        for (const auto& id : choice.nodes) {
            const auto* one = node(id);
            if (!first || !one || one->kind != first->kind) return {};
            out.push_back({.what = Owner::What::node, .node = id});
        }
        // (Links chosen along with nodes, by a rectangle: the nodes'.)
        return out;
    }
    for (const auto i : choice.links) out.push_back({.what = Owner::What::link, .node = {}, .link = i});
    return out;
}

// --- the properties -------------------------------------------------------------------

const Properties* Editing::properties(const Owner& owner) const noexcept {
    switch (owner.what) {
    case Owner::What::document: return &now_.document->properties;
    case Owner::What::node: {
        const auto* n = node(owner.node);
        return n ? &n->properties : nullptr;
    }
    case Owner::What::link: return owner.link < links().size() ? &links()[owner.link].properties : nullptr;
    case Owner::What::outer: {
        const auto* n = outer_node();
        return n ? &n->properties : nullptr;
    }
    }
    return nullptr;
}

Properties* Editing::properties(Document& document, const Owner& owner) const noexcept {
    if (owner.what == Owner::What::document) return &document.properties;
    if (owner.what == Owner::What::outer) {
        auto* n = now_.inside.empty() ? nullptr : find(document, now_.inside);
        return n ? &n->properties : nullptr;
    }
    const auto graph = graph_in(document, now_.inside);
    if (!graph) return nullptr;
    if (owner.what == Owner::What::link) return owner.link < graph.links->size() ? &(*graph.links)[owner.link].properties : nullptr;
    for (auto& n : *graph.nodes)
        if (n.id == owner.node) return &n.properties;
    return nullptr;
}

const PropertyType* Editing::type(const Owner& owner, const std::string_view name) const noexcept {
    switch (owner.what) {
    case Owner::What::document: return named(schema_->properties, name);
    case Owner::What::node: {
        const auto* n = node(owner.node);
        const auto* kind = n ? schema_->node(n->kind) : nullptr;
        return kind ? property_type(*kind, outer(), name) : nullptr;
    }
    case Owner::What::link: return outer().links ? named(outer().links->properties, name) : nullptr;
    case Owner::What::outer: {
        if (now_.inside.empty()) return nullptr;
        const auto slash = now_.inside.rfind('/');
        return property_type(outer(), kind_in(*schema_, *now_.document, slash == std::string::npos ? std::string() : now_.inside.substr(0, slash)), name);
    }
    }
    return nullptr;
}

namespace {

[[nodiscard]] std::string property_name(const PropertyType* type, const std::string_view name) {
    return type && !type->label.empty() ? std::string(tr(type->label.c_str())) : std::string(name);
}

} // namespace

void Editing::set(const std::span<const Owner> owners, const std::string_view name, const Value& value) {
    const bool other = std::any_of(owners.begin(), owners.end(), [&](const Owner& owner) {
        const auto* all = properties(owner);
        const auto* was = all ? all->find(name) : nullptr;
        return all && (!was || !same(*was, value));
    });
    if (!other) return;
    const Gesture step(*this, property_name(type(owners.front(), name), name));
    auto& document = writable();
    for (const auto& owner : owners)
        if (auto* all = properties(document, owner)) all->set(name, value);
}

void Editing::unset(const std::span<const Owner> owners, const std::string_view name) {
    if (std::none_of(owners.begin(), owners.end(), [&](const Owner& owner) { const auto* all = properties(owner); return all && all->find(name); })) return;
    const Gesture step(*this, property_name(type(owners.front(), name), name));
    auto& document = writable();
    for (const auto& owner : owners)
        if (auto* all = properties(document, owner)) all->erase(name);
}

void Editing::set_note(const Owner& owner, std::string note) {
    if (owner.what == Owner::What::document) return;
    const auto* n = owner.what == Owner::What::node ? node(owner.node) : owner.what == Owner::What::outer ? outer_node() : nullptr;
    const bool link = owner.what == Owner::What::link && owner.link < links().size();
    if ((!n && !link) || (n ? n->note : links()[owner.link].note) == note) return;
    const Gesture step(*this, tr("Note"));
    if (owner.what == Owner::What::outer) {
        find(writable(), now_.inside)->note = std::move(note);
        return;
    }
    const auto graph = here();
    if (link) {
        (*graph.links)[owner.link].note = std::move(note);
        return;
    }
    for (auto& one : *graph.nodes)
        if (one.id == owner.node) one.note = std::move(note);
}

void Editing::set_label(std::string label) {
    if (now_.document->label == label) return;
    const Gesture step(*this, tr("The graph's name"));
    writable().label = std::move(label);
}

// --- nodes and links --------------------------------------------------------------------

bool Editing::may_add(const std::string_view kind) const noexcept { return is_in(outer().contains, kind); }

void Editing::complete(Node& node) const {
    const auto& kind = outer();
    for (const auto& p : kind.child_properties) {
        if (!p.required || node.properties.find(p.name)) continue;
        if (p.otherwise.kind != json5::Kind::null) {
            node.properties.set(p.name, p.otherwise);
            continue;
        }
        // A place in a blend: past the farthest one there.
        std::optional<double> far;
        for (const auto& other : nodes()) {
            const auto* v = other.properties.find(p.name);
            if (!v) continue;
            const auto* number = v->is_number() ? v : v->is_array() && !v->items.empty() && v->items[0].is_number() ? &v->items[0] : nullptr;
            if (number) far = (std::max)(far.value_or(number->number), number->number);
        }
        const double x = far ? *far + 1.0 : 0.0;
        if (p.kind == PropertyKind::point) node.properties.set(p.name, list({number(x), number(0.0)}));
        else if (p.kind == PropertyKind::real || p.kind == PropertyKind::integer) node.properties.set(p.name, number(p.max ? (std::min)(x, *p.max) : x));
    }
    // A parameter it cannot do without: the first that fits.
    if (const auto* own = schema_->node(node.kind)) {
        std::set<std::string> taken;
        for (const auto& p : own->properties) {
            if (!p.required || p.kind != PropertyKind::parameter || node.properties.find(p.name)) continue;
            const Parameter* fits = nullptr;
            for (const auto& parameter : now_.document->parameters) {
                if (!p.parameters.empty() && std::find(p.parameters.begin(), p.parameters.end(), parameter.type) == p.parameters.end()) continue;
                if (!fits || taken.contains(fits->name)) fits = &parameter;
            }
            if (!fits) continue;
            node.properties.set(p.name, text(fits->name));
            taken.insert(fits->name);
        }
    }
}

std::string Editing::add(const std::string_view kind, const Point at, std::string& id, const std::string_view wanted, const Properties& properties) {
    const auto* type = schema_->node(kind);
    if (!type) return trf("there is no node of the kind \"%s\"", std::string(kind).c_str());
    if (!may_add(kind)) return trf("a node of this kind may not be here: %s", tr(type->label.c_str()));
    const Gesture step(*this, trf("New node: %s", tr(type->label.c_str())));
    std::string name(wanted);
    for (auto& c : name)
        if (!good_id(std::string_view(&c, 1))) c = '_';
    id = free_id(nodes(), name.empty() ? kind : std::string_view(name));
    auto node = make_node(*schema_, kind, id, snapped(at));
    for (const auto& p : properties.all()) node.properties.set(p.name, p.value);
    complete(node);
    here().nodes->push_back(std::move(node));
    choose({.nodes = {id}, .links = {}});
    return {};
}

std::string Editing::why_not_link(const std::string_view from, const std::string_view from_pin, const std::string_view to, const std::string_view to_pin) const {
    const auto& kind = outer();
    if (!kind.links) return tr("the nodes here are not linked");
    const bool any = from == any_node;
    const auto* a = any ? nullptr : node(from);
    const auto* b = node(to);
    if (any && !kind.links->from_any) return tr("a link from \"*\" may not be here");
    if (!any && !a) return trf("there is no node \"%s\" here", std::string(from).c_str());
    if (to == any_node) return tr("a link leads from here, not to here");
    if (!b) return trf("there is no node \"%s\" here", std::string(to).c_str());
    if (a == b && !kind.links->to_itself) return tr("a link from a node to itself");
    if (!kind.links->pins) return from_pin.empty() && to_pin.empty() ? std::string() : std::string(tr("the nodes here have no pins"));
    const auto pin = [&](const Node* n, const std::string_view name, const bool input) -> const Pin* {
        const auto* own = n ? schema_->node(n->kind) : nullptr;
        if (!own) return nullptr;
        for (const auto& p : own->pins)
            if (p.name == name && p.input == input) return &p;
        return nullptr;
    };
    const auto* out = pin(a, from_pin, false);
    const auto* in = pin(b, to_pin, true);
    if (!any && !out) return pin(a, from_pin, true) ? std::string(tr("two inputs are not joined")) : trf("the node \"%s\" has no pin \"%s\" there", std::string(from).c_str(), std::string(from_pin).c_str());
    if (!in) return pin(b, to_pin, false) ? std::string(tr("two outputs are not joined")) : trf("the node \"%s\" has no pin \"%s\" there", std::string(to).c_str(), std::string(to_pin).c_str());
    if (out && !out->type.empty() && !in->type.empty() && out->type != in->type) return trf("pins of different types: %s and %s", out->type.c_str(), in->type.c_str());
    return {};
}

std::string Editing::link(const std::string_view from, const std::string_view from_pin, const std::string_view to, const std::string_view to_pin, const Properties& properties) {
    if (auto why = why_not_link(from, from_pin, to, to_pin); !why.empty()) return why;
    const auto& kind = *outer().links;
    if (kind.pins)
        for (const auto& l : links())
            if (l.from == from && l.from_pin == from_pin && l.to == to && l.to_pin == to_pin) return {}; // it is there
    const Gesture step(*this, trf("New link: %s -> %s", std::string(from).c_str(), std::string(to).c_str()));
    Link made{.from = std::string(from), .from_pin = std::string(from_pin), .to = std::string(to), .to_pin = std::string(to_pin)};
    for (const auto& p : kind.properties)
        if (p.required && p.otherwise.kind != json5::Kind::null) made.properties.set(p.name, p.otherwise);
    for (const auto& p : properties.all()) made.properties.set(p.name, p.value);
    const auto graph = here();
    if (kind.pins) {
        // A pin that takes one link: the new one in the place of the old.
        const auto* own = schema_->node(node(to)->kind);
        const auto in = std::find_if(own->pins.begin(), own->pins.end(), [&](const Pin& p) { return p.input && p.name == to_pin; });
        if (!in->many) std::erase_if(*graph.links, [&](const Link& l) { return l.to == to && l.to_pin == to_pin; });
    }
    graph.links->push_back(std::move(made));
    choose({.nodes = {}, .links = {graph.links->size() - 1}});
    return {};
}

std::string Editing::relink(const std::size_t index, const bool end, const std::string_view other, const std::string_view pin) {
    if (index >= links().size()) return tr("there is no such link");
    const auto was = links()[index];
    const auto from = end ? was.from : std::string(other), from_pin = end ? was.from_pin : std::string(pin);
    const auto to = end ? std::string(other) : was.to, to_pin = end ? std::string(pin) : was.to_pin;
    if (from == was.from && from_pin == was.from_pin && to == was.to && to_pin == was.to_pin) return {};
    if (auto why = why_not_link(from, from_pin, to, to_pin); !why.empty()) return why;
    return together(tr("The link's end"), [&]() -> std::string {
        auto graph = here();
        if (outer().links->pins) {
            graph.links->erase(graph.links->begin() + static_cast<std::ptrdiff_t>(index));
            return link(from, from_pin, to, to_pin, was.properties);
        }
        auto& l = (*graph.links)[index];
        l.from = from, l.to = to;
        choose({.nodes = {}, .links = {index}});
        return {};
    });
}

namespace {

// The pin of a kind that a link from or to a pin fits.
[[nodiscard]] const Pin* fitting(const NodeKind& kind, const Pin* other, const bool input) noexcept {
    for (const auto& p : kind.pins)
        if (p.input == input && (!other || p.type.empty() || other->type.empty() || p.type == other->type)) return &p;
    return nullptr;
}

[[nodiscard]] const Pin* pin_named(const NodeKind* kind, const std::string_view name, const bool input) noexcept {
    if (kind)
        for (const auto& p : kind->pins)
            if (p.name == name && p.input == input) return &p;
    return nullptr;
}

} // namespace

bool Editing::may_link_new(const std::string_view kind, const std::string_view other, const std::string_view pin, const bool to_it) const {
    const auto* type = schema_->node(kind);
    if (!type || !may_add(kind) || !outer().links) return false;
    if (!outer().links->pins) return to_it || other != any_node;
    const auto* n = node(other);
    const auto* own = n ? pin_named(schema_->node(n->kind), pin, !to_it) : nullptr;
    return own && fitting(*type, own, to_it);
}

std::string Editing::add_linked(const std::string_view kind, const Point at, const std::string_view other, const std::string_view pin, const bool to_it, std::string& id,
                                const Properties& properties) {
    if (!may_link_new(kind, other, pin, to_it)) return tr("this node cannot be linked there");
    const auto* type = schema_->node(kind);
    std::string own_pin;
    if (outer().links->pins) own_pin = fitting(*type, pin_named(schema_->node(node(other)->kind), pin, !to_it), to_it)->name;
    return together(trf("New node: %s", tr(type->label.c_str())), [&] {
        if (auto error = add(kind, at, id, {}, properties); !error.empty()) return error;
        auto error = to_it ? link(other, pin, id, own_pin) : link(id, own_pin, other, pin);
        choose({.nodes = {id}, .links = {}});
        return error;
    });
}

std::string Editing::erase_chosen() {
    const auto choice = now_.choice;
    if (choice.nodes.empty() && choice.links.empty()) return choice.any ? std::string(tr("this source is always here")) : std::string();
    const Gesture step(*this, choice.nodes.size() == 1 ? trf("Delete %s", choice.nodes.front().c_str()) : choice.nodes.empty() ? std::string(tr("Delete the link")) : std::string(tr("Delete the nodes")));
    const auto graph = here();
    std::size_t index = 0;
    std::erase_if(*graph.links, [&](const Link& l) { return choice.has(index++) || choice.has(l.from) || choice.has(l.to); });
    std::erase_if(*graph.nodes, [&](const Node& n) { return choice.has(n.id); });
    choose_none();
    return {};
}

void Editing::move_chosen(const Point by, const bool snap, const std::optional<Point> any_from) {
    if (depth_ == 0 || (now_.choice.nodes.empty() && !now_.choice.any)) return;
    // From where the gesture found them: a grid's steps do not add up.
    const auto& before = nodes_in(*before_.document, before_.inside);
    const auto& choice = now_.choice;
    const auto was_at = [&](const std::string& id) -> std::optional<Point> {
        for (const auto& n : before)
            if (n.id == id) return n.at;
        return std::nullopt;
    };
    // The first one lands on the grid, the others keep their places beside it.
    Point shift = by;
    if (snap) {
        std::optional<Point> first;
        for (const auto& id : choice.nodes)
            if (!first) first = was_at(id);
        if (!first && choice.any) first = any_from;
        if (first) shift = snapped(*first + by) - *first;
    }
    if (!changed_ && std::fabs(shift.x) + std::fabs(shift.y) < 0.01f) return;
    const auto graph = here();
    for (auto& n : *graph.nodes)
        if (choice.has(n.id))
            if (const auto was = was_at(n.id)) n.at = *was + shift;
    if (choice.any && any_from) *graph.any_at = *any_from + shift;
}

void Editing::place(const std::vector<std::pair<std::string, Point>>& places, const std::optional<Point> any, const std::string& name) {
    const auto other = std::any_of(places.begin(), places.end(), [&](const auto& p) { const auto* n = node(p.first); return n && n->at != p.second; });
    const auto& was = canvas().any_at;
    if (!other && (!any || was == any)) return;
    const Gesture step(*this, name);
    const auto graph = here();
    for (const auto& [id, at] : places)
        for (auto& n : *graph.nodes)
            if (n.id == id) n.at = at;
    if (any) *graph.any_at = any;
}

std::string Editing::rename(const std::string_view which, const std::string_view to) {
    const std::string id(which); // (it may be the document's own)
    if (id == to) return {};
    if (!node(id)) return trf("there is no node \"%s\" here", id.c_str());
    if (!good_id(to)) return trf("\"%s\" is no id: letters a-z, figures, _ and -", std::string(to).c_str());
    if (node(to)) return trf("there is a node \"%s\" here already", std::string(to).c_str());
    const Gesture step(*this, trf("Rename %s", id.c_str()));
    const auto path = path_of(id);
    (void)rename_node(writable(), *schema_, path, to);
    for (auto& chosen : now_.choice.nodes)
        if (chosen == id) chosen = std::string(to);
    return {};
}

void Editing::shift_chosen(const bool later) {
    const auto choice = now_.choice;
    const auto& all = nodes();
    if (choice.nodes.empty() || all.empty()) return;
    if (choice.has(later ? all.back().id : all.front().id)) return; // at the end already
    const Gesture step(*this, later ? tr("Later in the order") : tr("Earlier in the order"));
    auto& list = *here().nodes;
    // (Two that change places keep their places on the canvas's column.)
    const auto swap = [&](Node& a, Node& b) {
        std::swap(a, b);
        std::swap(a.at, b.at);
    };
    if (later) {
        for (std::size_t i = list.size() - 1; i-- > 0;)
            if (choice.has(list[i].id)) swap(list[i], list[i + 1]);
    } else {
        for (std::size_t i = 1; i < list.size(); ++i)
            if (choice.has(list[i].id)) swap(list[i], list[i - 1]);
    }
}

// --- copying -------------------------------------------------------------------------------

std::string Editing::copy() const {
    const auto& choice = now_.choice;
    if (choice.nodes.empty()) return {};
    Document out{.kind = schema_->kind};
    for (const auto& n : nodes())
        if (choice.has(n.id)) out.nodes.push_back(n);
    for (const auto& l : links())
        if (choice.has(l.to) && (choice.has(l.from) || (l.from == any_node && choice.any))) out.links.push_back(l);
    out.properties.set(copied_inside, text(outer().name));
    // The parameters and the records they name.
    const auto wrapped = [&] {
        // (Their properties as the open graph gives them their types.)
        std::set<std::string> parameters;
        std::set<std::pair<std::string, std::string>> records;
        auto schema = *schema_;
        schema.top = outer();
        auto copy = out;
        copy.properties = {};
        each_property(copy, schema, [&](const Value& value, const PropertyType& type) {
            if (type.kind == PropertyKind::parameter || (type.or_parameter && value.is_string())) parameters.insert(value.string);
            else if (type.kind == PropertyKind::entry) records.emplace(type.refers, value.string);
            else if (type.kind == PropertyKind::conditions)
                for (const auto& item : value.items) {
                    std::string error;
                    if (const auto condition = item.is_string() ? read_condition(item.string, error) : std::nullopt) parameters.insert(condition->parameter);
                }
        });
        return std::pair{parameters, records};
    }();
    for (const auto& p : now_.document->parameters)
        if (wrapped.first.contains(p.name)) out.parameters.push_back(p);
    for (const auto& type : schema_->properties) {
        const auto* all = type.kind == PropertyKind::records ? now_.document->properties.find(type.name) : nullptr;
        if (!all) continue;
        std::vector<Value> taken;
        for (const auto& record : all->items)
            if (const auto* name = record.find("name"); name && name->is_string() && wrapped.second.contains({type.name, name->string})) taken.push_back(record);
        if (!taken.empty()) out.properties.set(type.name, list(std::move(taken)));
    }
    return write(out);
}

std::string Editing::paste(const std::string_view text, const std::optional<Point> at) {
    std::vector<Message> messages;
    auto from = read(text, messages);
    if (!from || from->nodes.empty()) return tr("there is no graph in the clipboard");
    if (from->kind != schema_->kind) return trf("a graph of the kind \"%s\", not \"%s\"", from->kind.c_str(), schema_->kind.c_str());
    const auto& here_kind = outer();
    std::string refused;
    for (const auto& n : from->nodes)
        if (!may_add(n.kind)) refused = n.kind;
    if (!refused.empty()) {
        const auto* kind = schema_->node(refused);
        return trf("a node of this kind may not be here: %s", kind ? tr(kind->label.c_str()) : refused.c_str());
    }
    const Gesture step(*this, tr("Paste"));
    // What the graph it was in gave its nodes does nothing in one that does not.
    const auto was_in = from->properties.text_or(copied_inside, "");
    const auto* was_kind = was_in == schema_->top.name ? &schema_->top : schema_->node(was_in);
    std::vector<std::pair<std::string, std::string>> renamed;
    std::optional<Point> corner;
    for (const auto& n : from->nodes)
        if (n.at) corner = corner ? Point{(std::min)(corner->x, n.at->x), (std::min)(corner->y, n.at->y)} : *n.at;
    const auto shift = at && corner ? snapped(*at) - *corner : Point{canvas::grid * 2.0f, canvas::grid * 2.0f};
    Choice choice;
    for (auto& n : from->nodes) {
        const auto old = n.id;
        n.id = free_id(nodes(), old);
        renamed.emplace_back(old, n.id);
        n.at = n.at ? std::optional(*n.at + shift) : at;
        const auto* kind = schema_->node(n.kind);
        if (was_kind && kind)
            for (const auto& p : was_kind->child_properties)
                if (!property_type(*kind, here_kind, p.name)) n.properties.erase(p.name);
        complete(n);
        choice.nodes.push_back(n.id);
        here().nodes->push_back(std::move(n));
    }
    const auto now_named = [&](std::string& id) {
        for (const auto& [old, id_now] : renamed)
            if (id == old) {
                id = id_now;
                return;
            }
    };
    if (here_kind.links) {
        const auto graph = here();
        for (auto& l : from->links) {
            if (l.from == any_node && !here_kind.links->from_any) continue;
            if (l.from_pin.empty() == here_kind.links->pins && l.from != any_node) continue;
            now_named(l.from);
            now_named(l.to);
            graph.links->push_back(std::move(l));
        }
    }
    // What the document lacks comes along.
    auto& document = writable();
    for (auto& p : from->parameters)
        if (!document.parameter(p.name)) document.parameters.push_back(std::move(p));
    for (const auto& type : schema_->properties) {
        const auto* more = type.kind == PropertyKind::records ? from->properties.find(type.name) : nullptr;
        if (!more || !more->is_array()) continue;
        const auto* has = document.properties.find(type.name);
        auto all = has && has->is_array() ? *has : list({});
        for (const auto& record : more->items) {
            const auto* name = record.find("name");
            const bool there = name && std::any_of(all.items.begin(), all.items.end(), [&](const Value& r) { const auto* own = r.find("name"); return own && same(*own, *name); });
            if (!there) all.items.push_back(record);
        }
        if (!all.items.empty()) document.properties.set(type.name, std::move(all));
    }
    choose(std::move(choice));
    return {};
}

std::string Editing::cut(std::string& text) {
    text = copy();
    return text.empty() ? std::string() : erase_chosen();
}

std::string Editing::duplicate() {
    const auto text = copy();
    if (text.empty()) return {};
    return together(tr("Duplicate"), [&] { return paste(text, std::nullopt); });
}

// --- the parameters --------------------------------------------------------------------------

std::string Editing::add_parameter(const ParameterType type, const std::string_view wanted, std::string& name) {
    if (std::find(schema_->parameters.begin(), schema_->parameters.end(), type) == schema_->parameters.end())
        return trf("a graph of this kind has no parameters of the type %s", std::string(name_of(type)).c_str());
    std::string base(wanted.empty() ? std::string_view("parameter") : wanted);
    for (auto& c : base)
        if (!good_id(std::string_view(&c, 1)) || c == '-') c = '_';
    name = base;
    for (int n = 2; document().parameter(name); ++n) name = base + std::to_string(n);
    const Gesture step(*this, trf("New parameter: %s", name.c_str()));
    writable().parameters.push_back({.name = name, .type = type});
    return {};
}

std::string Editing::erase_parameter(const std::string_view which) {
    const std::string name(which);
    if (!document().parameter(name)) return trf("the graph has no parameter \"%s\"", name.c_str());
    const Gesture step(*this, trf("Delete the parameter %s", name.c_str()));
    std::erase_if(writable().parameters, [&](const Parameter& p) { return p.name == name; });
    return {};
}

std::string Editing::rename_parameter(const std::string_view which, const std::string_view to) {
    const std::string from(which);
    if (from == to) return {};
    if (!document().parameter(from)) return trf("the graph has no parameter \"%s\"", from.c_str());
    if (!good_id(to) || to.find('-') != std::string_view::npos) return trf("\"%s\" is no parameter's name: letters a-z, figures and _", std::string(to).c_str());
    if (document().parameter(to)) return trf("there is a parameter \"%s\" already", std::string(to).c_str());
    const Gesture step(*this, trf("Rename the parameter %s", from.c_str()));
    (void)graph::rename_parameter(writable(), *schema_, from, to);
    return {};
}

std::string Editing::set_parameter(const std::string_view which, const Parameter& to) {
    const std::string name(which);
    const auto* was = document().parameter(name);
    if (!was) return trf("the graph has no parameter \"%s\"", name.c_str());
    if (to.min && to.max && *to.min > *to.max) return tr("\"min\" is over \"max\"");
    if (was->type == to.type && was->otherwise == to.otherwise && was->min == to.min && was->max == to.max && was->unit == to.unit && was->label == to.label) return {};
    const Gesture step(*this, trf("The parameter %s", name.c_str()));
    for (auto& p : writable().parameters) {
        if (p.name != name) continue;
        auto own = p.name;
        p = to;
        p.name = std::move(own);
        if (p.type == ParameterType::boolean) p.otherwise = p.otherwise != 0.0 ? 1.0 : 0.0;
        if (p.type == ParameterType::integer) p.otherwise = std::round(p.otherwise);
        // A bool and a trigger have no limits.
        if (p.type == ParameterType::boolean || p.type == ParameterType::trigger) p.min = p.max = std::nullopt, p.unit.clear();
        if (p.type == ParameterType::trigger) p.otherwise = 0.0;
    }
    return {};
}

void Editing::shift_parameter(const std::string_view name, const bool later) {
    const auto& all = document().parameters;
    const auto it = std::find_if(all.begin(), all.end(), [&](const Parameter& p) { return p.name == name; });
    if (it == all.end() || (later ? it + 1 == all.end() : it == all.begin())) return;
    const auto index = static_cast<std::size_t>(it - all.begin());
    const Gesture step(*this, tr("The parameters' order"));
    auto& list = writable().parameters;
    std::swap(list[index], list[later ? index + 1 : index - 1]);
}

// --- the records ------------------------------------------------------------------------------

namespace {

[[nodiscard]] bool named_so(const Value& record, const std::string_view name) {
    const auto* own = record.is_object() ? record.find("name") : nullptr;
    return own && own->is_string() && own->string == name;
}

} // namespace

std::string Editing::add_record(const std::string_view list_name, const std::string_view wanted, std::string& name) {
    const auto* type = named(schema_->properties, list_name);
    if (!type || type->kind != PropertyKind::records) return trf("a graph of this kind has no list \"%s\"", std::string(list_name).c_str());
    const auto* has = document().properties.find(list_name);
    auto all = has && has->is_array() ? *has : list({});
    const std::string base(wanted.empty() ? std::string_view("new") : wanted);
    name = base;
    for (int n = 2; std::any_of(all.items.begin(), all.items.end(), [&](const Value& r) { return named_so(r, name); }); ++n) name = base + std::to_string(n);
    Value record;
    record.kind = json5::Kind::object;
    for (const auto& field : type->fields) {
        if (field.name == "name") record.members.emplace_back("name", text(name));
        else if (!field.required) continue;
        else if (field.otherwise.kind != json5::Kind::null) record.members.emplace_back(field.name, field.otherwise);
        else if (field.kind == PropertyKind::texts || field.kind == PropertyKind::conditions || field.kind == PropertyKind::records) record.members.emplace_back(field.name, list({}));
    }
    all.items.push_back(std::move(record));
    const Gesture step(*this, trf("New: %s", name.c_str()));
    writable().properties.set(list_name, std::move(all));
    return {};
}

std::string Editing::erase_record(const std::string_view list_name, const std::string_view which) {
    const std::string name(which);
    const auto* has = document().properties.find(list_name);
    if (!has || std::none_of(has->items.begin(), has->items.end(), [&](const Value& r) { return named_so(r, name); }))
        return trf("there is no \"%s\" in \"%s\"", std::string(name).c_str(), std::string(list_name).c_str());
    auto all = *has;
    std::erase_if(all.items, [&](const Value& r) { return named_so(r, name); });
    const Gesture step(*this, trf("Delete %s", std::string(name).c_str()));
    if (all.items.empty()) writable().properties.erase(list_name);
    else writable().properties.set(list_name, std::move(all));
    return {};
}

std::string Editing::rename_record(const std::string_view list_name, const std::string_view which, const std::string_view to) {
    const std::string from(which);
    if (from == to) return {};
    if (to.empty()) return tr("a name is needed");
    auto copy = document();
    if (!rename_entry(copy, *schema_, list_name, from, to)) return trf("there is a \"%s\" already", std::string(to).c_str());
    const Gesture step(*this, trf("Rename %s", std::string(from).c_str()));
    writable() = std::move(copy);
    return {};
}

std::string Editing::set_record(const std::string_view list_name, const std::string_view which, const std::string_view field, const std::optional<Value>& value) {
    const std::string name(which);
    const auto* has = document().properties.find(list_name);
    if (!has) return trf("there is no \"%s\" in \"%s\"", std::string(name).c_str(), std::string(list_name).c_str());
    auto all = *has;
    for (auto& record : all.items) {
        if (!named_so(record, name)) continue;
        const auto it = std::find_if(record.members.begin(), record.members.end(), [&](const auto& m) { return m.first == field; });
        if (value && it != record.members.end()) {
            if (same(it->second, *value)) return {};
            it->second = *value;
        } else if (value) {
            record.members.emplace_back(std::string(field), *value);
        } else if (it != record.members.end()) {
            record.members.erase(it);
        } else {
            return {};
        }
        const auto* type = named(schema_->properties, list_name);
        const Gesture step(*this, property_name(type ? named(type->fields, field) : nullptr, field));
        writable().properties.set(list_name, std::move(all));
        return {};
    }
    return trf("there is no \"%s\" in \"%s\"", std::string(name).c_str(), std::string(list_name).c_str());
}

} // namespace openrts::graph
