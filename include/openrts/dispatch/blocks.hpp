// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The consoles' panels as data (docs/native-signalling-implementation.md,
// "The user's side"): a window's content is a list of blocks (a title, a
// grid of properties, a table, a row of controls, a tree, a card, a diagram
// with what is drawn over it, ...), each drawn by real ImGui widgets. The
// plan's screens (arm/demo/NN-*.json5) are such lists read from JSON5; the
// live consoles build the same blocks from the state they mirror, so a
// screen of the plan and the window in work are one code.
//
// A control that asks for something carries an `action`: the text the host
// (the АРМ's session, the demo) gets when it is clicked.

#include <openrts/core/json5.hpp>
#include <openrts/diagram/draw.hpp>
#include <openrts/diagram/layout.hpp>
#include <openrts/signalling/aspect_table.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

struct ImFont;

namespace openrts::dispatch {

// What a coloured mark means (its colour follows): never colour alone, a
// word always goes with it.
enum class Tone : std::uint8_t {
    normal,
    ok,
    warn,
    error,
    info,
    neutral,
    disabled,
    moving,
    blocked,
    local,
    nodata,  // no data from the server (magenta)
    release, // a timed release running (amber)
    preview, // what a command would do (light blue)
    callout, // the plan's numbered marks (violet)
    route,   // a set train route (green)
    shunt,   // a shunting route (yellow)
};

struct Chip {
    std::string text;
    Tone tone = Tone::neutral;
    std::string icon; // "bell", "lock", "key"; empty: a dot
};

struct Property {
    std::string label;
    std::string value;
    Tone tone = Tone::normal;
};

struct Fonts {
    ImFont* ui = nullptr;
    ImFont* bold = nullptr;
    ImFont* title = nullptr;   // the object panel's name
    ImFont* heading = nullptr; // a legend cell's name
    diagram::Fonts diagram;
};

// A stretch's track in the cells under the diagram (the dispatcher among the
// testers, 2026-12-11/13/14): its control lamp, its direction lamps, the state
// in words and the two buttons.
struct StretchTrack {
    std::string track;
    bool busy = false;
    int dir = +1;          // on the screen
    bool receiving = true; // the station receives on it (yellow), or sends (green)
    std::string pending;   // "", "wait" (a change waits for consent), "consent" (asked of us)
    std::string change_action;
    std::string consent_action;
    // Pressed once: the command is chosen and not sent, the button now reads
    // «Подтвердить» and its action sends it (testers 2026-12-25: «ничего не
    // происходит»; the command waited for the button under the diagram).
    bool confirm_change = false;
    bool confirm_consent = false;
    // Grey while they would do nothing: the direction is asked by the station
    // that receives, a consent given only to a change that waits for it.
    bool can_change = true;
    bool can_consent = true;
    // A semi-automatic block (`pending` flashes the arrow and unfolds the cells as above): the lamp in words and
    // the two buttons' own texts, by its state.
    bool semi = false;
    bool idle = false; // no consent either way
    std::string word;
    Tone word_tone = Tone::normal;
    std::string first, second;
};

// A track's key-staff (ключ-жезл) under the stretch's tracks: where it is, in words, and what its button does.
struct StretchKey {
    std::string text;   // «ключ-жезл пути I: в аппарате»
    std::string button; // «Вставить ключ-жезл»; empty: none
    std::string action;
    bool out = false;   // withdrawn
};

struct StretchCells {
    std::string title;
    std::vector<StretchTrack> tracks;
    std::vector<StretchKey> keys;
    bool right = false;
    bool buttons = true; // false: only to look at
};

// One thing in a row of controls. kind: text, chip, train, button, toggle,
// radio, check, combo, input, slider, progress, countdown, lamp, icon, mark,
// key, gap, segment, right (what follows is laid from the right edge).
struct Item {
    std::string kind = "text";
    std::string text;
    std::string sub;    // a button's second line; an input's hint; a combo's label after it
    std::string key;    // a button's key at its right, dim
    std::string icon;   // an icon's name; a chip's icon; a lamp's colour
    std::string action; // what a click asks of the host
    std::string font;   // "", bold, small, heading, title, sans, sans_bold, mono
    Tone tone = Tone::normal;
    float width = 0.0f; // px; 0: as needed
    float height = 0.0f;
    float fraction = 0.0f; // a progress bar's, a countdown's, a slider's
    int number = 0;        // a mark's
    bool on = false;       // toggle, radio, check
    bool disabled = false;
    bool chosen = false; // a button lit as the chosen one
    bool responsible = false;
    bool dim = false;
    bool wrap = false; // a text taking the row's spare width, wrapped in it
    bool flashing = false; // a lamp's: it blinks (a ring around it in a still picture)
    std::string fill;      // a table cell's background by this tone (on the cell's first item)
    diagram::TrainTag train;
    std::vector<std::string> options; // a combo's, a segment's
    int selected = -1;
};

struct Column {
    std::string title;
    float width = 0.0f; // px; 0: its share of what is left
    float weight = 1.0f;
    char align = 'l'; // l, m, r
};

struct Row {
    std::vector<std::vector<Item>> cells;
    Tone tone = Tone::normal; // its texts' colour unless a cell says
    std::string fill;         // "", or a tone's name: the row's background tinted
    bool selected = false;
    bool outline = false; // framed in its fill's (or the selection's) colour
    bool dim = false;
    float height = 0.0f;
    std::string action;
};

struct Node {
    std::string icon; // ok, fail, info, clock, warn; empty: a bullet
    std::string text;
    Tone tone = Tone::normal;
    bool open = true;
    bool selected = false;
    bool bold = false;
    std::vector<Node> children;
    std::string action; // clicked: asked of the host; a node with children then opens by it, not by itself
};

// A legend's row: a symbol (line, dots, dash, dashed, thin, thick, gap,
// release, frame, dashframe, lamp, ring, swmoving, swframe, cross, box, dim,
// badge, chip, variant, an icon's name, ...), its colour(s) by meaning, its words.
struct LegendItem {
    std::string symbol;
    std::vector<std::string> colours;
    std::string text;
};

// Something drawn over a diagram: a frame around an object, a numbered
// mark, a note, a label with a leader, a dimmed area, the mouse pointer.
// Positions are an object of the diagram or a point in grid units, moved by
// (dx, dy) px.
struct Overlay {
    std::string kind; // frame, ring, mark, note, label, leader, line, cursor, dim, pill, text, glow
    std::vector<diagram::Pick> objects; // what it is at: their boxes' union
    std::string corner = "c";           // where on that box: c, t, b, l, r, tl, tr, bl, br
    std::optional<diagram::Pick> to;    // a leader's other end
    std::vector<diagram::Point> points; // or grid points: its place, a rectangle's corners, a line
    float dx = 0.0f;
    float dy = 0.0f;
    std::string text;
    std::string title;
    std::vector<std::pair<std::string, Tone>> lines;
    Tone tone = Tone::error;
    bool toned = false; // the scene named the tone: a frame's number is drawn in it, not in the callouts' colour
    int number = 0;
    bool dash = false;
    std::string anchor = "mm"; // how its box sits on its place: l/m/r then t/m/b
    float pad = 2.0f;
    float width = 0.0f;
    float fraction = 0.0f;
    std::string font;
};

// A diagram to draw: its layout (by its file's name; empty: the scene's),
// its live state, the window onto it and what is drawn over it.
struct DiagramView {
    std::string station;
    const diagram::Layout* layout = nullptr; // found by the host when null
    diagram::LiveState state;
    std::optional<std::array<double, 4>> view;
    float yscale = 1.0f;
    bool section_names = true;
    bool track_numbers = true;
    bool stretches = true;
    bool platforms = true;
    bool stretch_arrows = true;
    bool train_numbers = true;
    bool frame = false; // a border around it
    std::vector<Overlay> overlays;
    // The state as the scene wrote it, read once the layout is known (its routes are named in the layout's table).
    std::shared_ptr<const core::json5::Value> pending_state;
};

struct MenuItem {
    std::string text;
    std::string key;    // its key, at the right
    std::string reason; // why it is not available, at the right
    std::string icon;   // "warn" before a responsible one
    std::string action;
    bool disabled = false;
    bool responsible = false;
    bool hovered = false;   // shown as under the cursor (a still picture)
    bool submenu = false;   // an arrow at its right
    bool separator = false; // a line, no item
};

struct Menu {
    std::string title; // dim, above the items
    std::vector<MenuItem> items;
    float width = 0.0f;
};

struct Block {
    // title, props, heading, text, row, buttons, table, tree, card, child,
    // columns, banner, legend, lights, reasons, timer, progress, diagram,
    // cells, menu, tabs, separator, spacer, or a registered kind (register_block).
    std::string kind = "text";
    std::string id; // names where it was drawn (Context::rects) for callouts
    std::string text;
    std::string sub;
    std::string lead; // a banner's bold start
    std::string icon;
    std::string font;
    Tone tone = Tone::normal;
    bool dim = false;
    std::optional<Chip> chip;
    std::vector<Property> properties;
    float label_width = 112.0f;
    std::vector<Item> items;
    int per_row = 2; // a buttons block's
    std::vector<Column> columns;
    std::vector<Row> rows;
    bool header = true;
    bool borders = true;
    std::vector<Node> nodes;
    std::string lenses;
    std::set<int> lit;
    std::set<int> flashing;
    std::vector<std::string> lens_texts;
    std::vector<Block> children;
    std::vector<float> widths; // columns': px, or below 1.5 a share
    float width = 0.0f;
    float height = 0.0f; // 0: as needed; below 0: the window's rest less that much
    float fraction = 0.0f;
    bool selected = false;
    bool border = true;
    bool disabled = false;
    std::shared_ptr<DiagramView> diagram;
    std::vector<StretchCells> cells;
    std::vector<LegendItem> legend;
    int legend_columns = 0; // 0: one row
    std::shared_ptr<Menu> menu;
    int active = 0; // a tabs block's: the tab shown first (its tabs are `children`: text the title, selected a close cross)
    int frames = 0; // how many frames it was drawn (the scene's tab is chosen on the first ones)
    std::shared_ptr<const core::json5::Value> data; // a registered kind's own
    std::shared_ptr<void> model;                    // what that kind made of its data (read once, kept here)
};

// What drawing needs and gives back, one frame.
struct Context {
    const Fonts* fonts = nullptr;
    double time = 0.0;
    bool still = false; // a still picture: flashing things lit, hovered marks kept
    // A station's layout by its file's name (empty: the scene's own).
    std::function<const diagram::Layout*(std::string_view)> layout;
    std::vector<std::string> actions;                                // asked for this frame
    std::map<std::string, ImRect, std::less<>> rects;                // blocks with an id: where they were drawn
    std::map<std::string, diagram::Geometry, std::less<>> diagrams;  // diagram blocks with an id
    std::map<std::string, const diagram::Layout*, std::less<>> layouts; // and their layouts
    diagram::Interaction interaction;                                // the diagram under the mouse: what is hovered and clicked
    std::string interaction_id;                                      // that diagram block's id
};

void draw_blocks(std::vector<Block>& blocks, Context& context);
// A row of items from the cursor, wrapped at the window's edge.
void draw_items(std::vector<Item>& items, Context& context);
// A menu's items (inside a popup or a window of its own); the item clicked.
std::optional<int> draw_menu(const Menu& menu, Context& context);
// A diagram with its overlays in `size` at the cursor.
diagram::Geometry draw_diagram(DiagramView& view, Context& context, ImVec2 size, const char* id);
// The codes in the rails beside the tracks, by the section's name: a strip under each of its pieces, КЖ in turns of
// red and yellow. Of a switch section only the way its route runs.
using CodesShown = std::map<std::string, signalling::CabCode, std::less<>>;
void draw_codes(const CodesShown& codes, const diagram::Layout& layout, const diagram::LiveState& state, const diagram::Geometry& geometry, const ImRect& rect);
void draw_overlays(const std::vector<Overlay>& overlays, const diagram::Layout& layout, const diagram::Geometry& geometry,
                   const ImRect& rect, Context& context);
void draw_legend(const std::vector<LegendItem>& items, int columns, Context& context);
// The height a legend laid in rows (columns 0) takes in that width.
[[nodiscard]] float legend_height(const std::vector<LegendItem>& items, float width);
// A stretch's cells at the cursor (side by side: left ones from the left
// edge, `right` ones from the right edge; one under another where they do
// not fit across); and the height they take in `width`.
void draw_cells(std::vector<StretchCells>& cells, Context& context);
[[nodiscard]] float cells_height(const std::vector<StretchCells>& cells, float width, const Context& context);
// The same folded to one line («Перегоны: развернуть»): each stretch's name, each track's name,
// control lamp and direction, and the words while a change waits; its width and height.
void draw_cells_line(const std::vector<StretchCells>& cells, Context& context);
[[nodiscard]] ImVec2 cells_line_size(const std::vector<StretchCells>& cells, const Context& context);

// The «Расписание» block of a train's card (client.hpp, TrainCard::schedule) at the cursor: nine
// columns under the dispatchers' own titles, which wrap inside their cells; `room`: the width it
// has (0: the window's). Wider than its room it scrolls sideways; no text goes past an edge.
// As a block: kind "schedule", its rows' cells one text each.
void draw_train_schedule(const std::vector<std::array<std::string, 9>>& rows, float room = 0.0f);

// A kind of block of one's own: drawn by `draw` (its data in Block::data).
using BlockDraw = std::function<void(Block&, Context&)>;
void register_block(std::string kind, BlockDraw draw);
// The kinds of the consoles' own groups of screens (dispatch/src/sheets_*.cpp); call once before drawing.
void register_sheet_blocks();

// Blocks from JSON5 (the plan's scenes; dispatch/src/blocks_json.cpp lists the keys).
[[nodiscard]] Block block_from(const core::json5::Value& value);
[[nodiscard]] std::vector<Block> blocks_from(const core::json5::Value* array);
[[nodiscard]] Item item_from(const core::json5::Value& value);
[[nodiscard]] std::vector<Item> items_from(const core::json5::Value* array);
[[nodiscard]] Menu menu_from(const core::json5::Value& value);
[[nodiscard]] Chip chip_from(const core::json5::Value& value);
[[nodiscard]] Tone tone_from(std::string_view name);
[[nodiscard]] std::optional<diagram::Pick> pick_from(const core::json5::Value* value);
[[nodiscard]] diagram::TrainTag train_from(const core::json5::Value& value);
[[nodiscard]] std::vector<LegendItem> legend_from(const core::json5::Value* array);
[[nodiscard]] std::vector<Overlay> overlays_from(const core::json5::Value* array);
[[nodiscard]] std::vector<StretchCells> cells_from(const core::json5::Value* array);
// A diagram's live state: routes by name from the layout's table, switches,
// signals, trains, ... (the keys of arm/demo/01-dsp-main.json5's `state`).
void live_state_from(const core::json5::Value& value, const diagram::Layout* layout, diagram::LiveState& state);
[[nodiscard]] std::shared_ptr<DiagramView> diagram_from(const core::json5::Value& value);

// Pieces in the consoles' style.
[[nodiscard]] unsigned int tone_colour(Tone tone);
// A chip at the cursor (or ending at `right_edge` when > 0): its box's width.
float chip(const Chip& chip, float right_edge = 0.0f);
[[nodiscard]] float chip_width(const Chip& chip);
// A numbered circle (the plan's callouts).
void number_mark(ImDrawList* list, float x, float y, int number, float radius = 10.0f, unsigned int colour = 0);
// Status icons beside the diagram's own (diagram::draw_icon): ok, fail,
// info, question, warn, clock, check, user, net.
void status_icon(ImDrawList* list, std::string_view name, ImVec2 centre, float size, unsigned int colour, unsigned int background);

} // namespace openrts::dispatch
