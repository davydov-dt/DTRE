// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A graph being edited (docs/graph-editor.md): the document, which of its
// graphs is open, what is chosen in it, and every command an editor has:
// add, link, move, delete, copy, paste, arrange, set, rename. Each command is
// one step, told as the state before it and after it (on_step: an editor puts
// them on its undo); what a hand does in many frames (a drag, a slider) is
// one too (begin, end). No window and no drawing here.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/graph/canvas.hpp>
#include <openrts/graph/document.hpp>
#include <openrts/graph/schema.hpp>

namespace openrts::graph {

// What is chosen in the open graph: nodes by their ids, links by their places
// in its list, the "any node" source.
struct Choice {
    std::vector<std::string> nodes;
    std::vector<std::size_t> links;
    bool any = false;

    [[nodiscard]] bool empty() const noexcept { return nodes.empty() && links.empty() && !any; }
    [[nodiscard]] bool has(std::string_view node) const noexcept;
    [[nodiscard]] bool has(std::size_t link) const noexcept;
    bool operator==(const Choice&) const = default;
};

// Whose properties: a node's or a link's of the open graph, the document's,
// the node's the open graph is in.
struct Owner {
    enum class What : std::uint8_t { document, node, link, outer } what = What::document;
    std::string node;
    std::size_t link = 0;
};

// A place in a document: a message's, a search's.
struct Place {
    std::string inside;                // the graph ("" the top's)
    std::string node;                  // a node of it ("" none)
    std::optional<std::size_t> link;   // or a link of it
    std::string parameter;             // or a parameter of the document's
    bool any = false;                  // or the "any node" source
};
// What a Message::where names; the top's graph when it names nothing.
[[nodiscard]] Place place_of(const Document& document, std::string_view where);

struct Found {
    Place place;
    std::string name;  // the node's path, the parameter's name
    std::string words; // what matched, or its kind
};
// The nodes and the parameters a search finds by their ids, labels, kinds,
// notes and values, whichever alphabet is typed in (ui::search_form).
[[nodiscard]] std::vector<Found> search(const Document& document, const Schema& schema, std::string_view text);

// A value as people read it: a condition as it is written, a choice by its
// label, a number with its unit.
[[nodiscard]] std::string value_words(const PropertyType& type, const Value& value);

class Editing {
public:
    struct State {
        std::shared_ptr<const Document> document;
        std::string inside;
        Choice choice;
    };
    using Step = std::function<void(const std::string& name, const State& before, const State& after)>;

    Editing(const Schema& schema, Document document);
    void on_step(Step step) { step_ = std::move(step); }

    [[nodiscard]] const Schema& schema() const noexcept { return *schema_; }
    [[nodiscard]] const Document& document() const noexcept { return *now_.document; }
    [[nodiscard]] const State& state() const noexcept { return now_; }
    // Another state in its place (an undo, a redo); no step.
    void put(const State& state);
    // The whole document another one (the file read again): a step.
    void replace(Document document, const std::string& name);
    // Grows with every change of the document.
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

    // --- where it is, what is chosen ---
    [[nodiscard]] const std::string& inside() const noexcept { return now_.inside; }
    [[nodiscard]] const NodeKind& outer() const noexcept; // the kind of the node it is in (Schema::top)
    [[nodiscard]] const Node* outer_node() const noexcept { return now_.inside.empty() ? nullptr : find(*now_.document, now_.inside); }
    [[nodiscard]] const std::vector<Node>& nodes() const noexcept;
    [[nodiscard]] const std::vector<Link>& links() const noexcept;
    [[nodiscard]] const Node* node(std::string_view id) const noexcept; // of the open graph
    [[nodiscard]] std::string path_of(std::string_view id) const { return now_.inside.empty() ? std::string(id) : now_.inside + "/" + std::string(id); }
    [[nodiscard]] CanvasGraph canvas() const;
    // The graph of a node opened ("" the top's). False: it has none.
    bool enter(std::string_view path);
    void leave(); // to the outer one, the node it was in chosen
    void go(const Place& place);
    [[nodiscard]] const Choice& choice() const noexcept { return now_.choice; }
    void choose(Choice choice); // those that are there
    void choose_none() { choose({}); }
    void choose_all();
    // What one property form is of: the one node or link, the nodes of one kind.
    [[nodiscard]] std::vector<Owner> owners() const;

    // --- a gesture: many changes, one step ---
    void begin(std::string name);
    void end();
    void cancel(); // as it was before
    [[nodiscard]] bool under_way() const noexcept { return depth_ > 0; }

    // --- the commands; "" done, else why not ---
    [[nodiscard]] bool may_add(std::string_view kind) const noexcept;
    // Added and chosen; `id` as it became. `wanted`: its id, if it is free.
    std::string add(std::string_view kind, Point at, std::string& id, std::string_view wanted = {}, const Properties& properties = {});
    // Whether a link may go so ("*": from any).
    [[nodiscard]] std::string why_not_link(std::string_view from, std::string_view from_pin, std::string_view to, std::string_view to_pin) const;
    std::string link(std::string_view from, std::string_view from_pin, std::string_view to, std::string_view to_pin, const Properties& properties = {});
    // A link's end put on another node.
    std::string relink(std::size_t link, bool end, std::string_view node, std::string_view pin);
    // A node added where a link was let go, and linked: `to_it` from the
    // given one to the new, else back. The first pin that fits is taken.
    std::string add_linked(std::string_view kind, Point at, std::string_view other, std::string_view pin, bool to_it, std::string& id, const Properties& properties = {});
    // Whether add_linked would do for a kind.
    [[nodiscard]] bool may_link_new(std::string_view kind, std::string_view other, std::string_view pin, bool to_it) const;
    std::string erase_chosen();
    // The chosen nodes (and the "any node" source, `any_from` where it is
    // drawn now) by so much from where the gesture found them.
    void move_chosen(Point by, bool snap, std::optional<Point> any_from = std::nullopt);
    // Each chosen node, or all of them, at its place; `any`: the source's.
    void place(const std::vector<std::pair<std::string, Point>>& places, std::optional<Point> any, const std::string& name);
    std::string rename(std::string_view id, std::string_view to);
    // A chosen node earlier or later among the others (Outer::ordered).
    void shift_chosen(bool later);
    void set(std::span<const Owner> owners, std::string_view name, const Value& value);
    void unset(std::span<const Owner> owners, std::string_view name);
    void set_note(const Owner& owner, std::string note);
    void set_label(std::string label); // the document's
    [[nodiscard]] const Properties* properties(const Owner& owner) const noexcept;
    [[nodiscard]] const PropertyType* type(const Owner& owner, std::string_view name) const noexcept;

    // The chosen nodes with the links between them, the parameters and the
    // records they name, as a graph's text; "" nothing chosen.
    [[nodiscard]] std::string copy() const;
    // Such a text into the open graph, its corner at `at` (none: a step
    // aside of where it was), chosen. What the document lacks of parameters
    // and records comes along.
    std::string paste(std::string_view text, std::optional<Point> at);
    std::string cut(std::string& text);
    std::string duplicate();

    std::string add_parameter(ParameterType type, std::string_view wanted, std::string& name);
    std::string erase_parameter(std::string_view name);
    std::string rename_parameter(std::string_view from, std::string_view to);
    // Its type, limits, unit, label (its name stays).
    std::string set_parameter(std::string_view name, const Parameter& to);
    void shift_parameter(std::string_view name, bool later);

    // The records of a list of the document's ("masks").
    std::string add_record(std::string_view list, std::string_view wanted, std::string& name);
    std::string erase_record(std::string_view list, std::string_view name);
    std::string rename_record(std::string_view list, std::string_view from, std::string_view to);
    std::string set_record(std::string_view list, std::string_view name, std::string_view field, const std::optional<Value>& value);

    // One step more of several commands: `work` done as a gesture, taken
    // back whole when it says why it could not be.
    std::string together(const std::string& name, const std::function<std::string()>& work);

private:
    [[nodiscard]] Document& writable();
    [[nodiscard]] Graph here() noexcept; // of writable()
    void keep_choice();
    [[nodiscard]] Properties* properties(Document& document, const Owner& owner) const noexcept;
    void complete(Node& node) const; // what the graph it is in asks of it

    const Schema* schema_;
    State now_, before_;
    std::shared_ptr<Document> own_; // now_'s while nobody else has it
    int depth_ = 0;
    bool changed_ = false;
    std::string name_;
    Step step_;
    std::uint64_t revision_ = 1;
};

} // namespace openrts::graph
