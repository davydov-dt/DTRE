// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Blocks from JSON5: the plan's scenes (arm/demo/NN-*.json5) are written in
// these keys (include/openrts/dispatch/blocks.hpp).
//
// A tone: ok, warn, error, info, neutral, dim (disabled), moving, blocked,
// local, nodata, release, preview, callout, route, shunt.
//
// An item of a row (a string is a plain text; "->" lays the rest from the
// right edge):
//   {text: "…", tone, dim, font, wrap, width}     font: bold, small, heading, title, sans, sans_bold, mono
//   {chip: "…", tone, icon}                        icon: bell, lock, key, warn, info, ok, fail, clock, user, net, ...
//   {button: "…", sub, key, tone, chosen, responsible, disabled, action, width, height}
//   {toggle: "…", on, disabled, action}            shown as «…: вкл» / «…: выкл»
//   {radio: "…", on}   {check: "…", on}
//   {combo: "shown", options: […], width, label}   {input: "…", hint, width}      width: -1: what is left of the row (a cell)
//   {slider: "shown", fraction, width, label}      {segment: […], selected, tone}
//   {progress: 0.4, text, tone, width, height}     {countdown: 0.7, text, tone, size}
//   {lamp: "red|yellow|green|white|blue|off", flashing}   {icon: "warn", tone, size}
//   fill: "warn" on a table cell's first item: that cell's background tinted (a tone or a colour of the diagram)
//   {mark: 1, tone}   {key: "F1"}   {gap: 12}      {train: {number, kind, dir, delay}}
//
// A block (its kind is its first key of these; id, tone, dim, disabled,
// width, height go with any; height below 0: the window's rest less that much):
//   {title: "…", chip: {text, tone, icon}, font}
//   {props: [["label", "value", "tone"], …], label_width}
//   {heading: "…"}                                 a line with a name on it
//   {text: "…", tone, dim, font, indent}           wrapped at the edge
//   {row: [items]}
//   {buttons: [items], per_row, height}            equal buttons, per_row in a row
//   {table: {columns: ["Name", {title, width, weight, align: "l|m|r"}], rows: [[cells] | {cells: […], tone, fill,
//            selected, outline, dim, height, action}], header, borders}, height}
//            a cell: "text" | an item | [items]
//   {tree: [nodes]}                                a node: "text" | {text, icon, tone, open, selected, bold, children}
//   {card: [blocks], tone, selected}               a framed box, a stripe of its tone at its left
//   {child: [blocks], border}                      a scrolling box of a set height
//   {columns: [[blocks], [blocks]], widths: [300, 1], borders}
//   {banner: "…", lead, sub, tone, icon, items: […]}
//   {legend: [["line", "route", "маршрут"], ["lamp", ["lamp_yellow", "lamp_green"], "…"]], columns}
//   {lights: "ЖЗКЖБ", lit: [2], flashing: [4], texts: […], radius}
//   {reasons: [["what", "what to do"], …], tone}   numbered
//   {timer: "…", sub, fraction, tone, icon, radius, lamp: "white"}   lamp: a lit lamp of that colour, no pie
//   {tabs: ["title" | {title, blocks, close}], active: 0}   a tab bar inside the window, the shown tab's blocks under it
//   {os_title: "…", scale}   {menu_bar: ["Файл", …], right, tone}   {status_line: [{text, tone}, "->", …]}
//                                                  a program window of its own in a picture of several (sheet 47)
//   {progress: 0.4, text, tone}
//   {diagram: {station, state, view: [x0, y0, x1, y1], yscale, section_names, track_numbers, stretches, platforms,
//              stretch_arrows, train_numbers, frame, overlays: […]}}
//   {cells: [{title, right, tracks: [{track, busy, dir, role: "send", pending, change, consent}]}]}
//   {menu: {title, items: ["-" | "text" | {text, key, reason, disabled, responsible, hovered, submenu, icon, action}]}}
//   {separator: true}   {spacer: 8}   {group: [blocks]}
//   {kind: "name", …}                              a kind registered by register_block(); the object is its data
//
// What is drawn over a diagram (`overlays`); <where> is ["signal", "Н"]
// (signal, switch, section, train), a list of those (their boxes together) or
// a grid point [x, y]; corner: c, t, b, l, r, tl, tr, bl, br; dx, dy in px:
//   {frame: <where> | [[x0, y0], [x1, y1]], tone, dash, pad, number, text}   the number in the frame's colour
//                                                  when `tone` is given, else in the callouts'
//   {ring: <where>, tone, radius, dash}            {mark: 1, at: <where>, tone}
//   {note: "title", lines: ["…", ["…", "tone"]], at: <where>, width, tone, anchor}
//   {label: "…", at: <where>, to: <object> | [x, y], tone, anchor}
//   {leader: <where>, to: <object> | [x, y], tone}
//   {line: [[x, y], …], tone, dash, width}         {glow: [[x, y], …], tone}
//   {cursor: <where>}   {dim: [[x0, y0], [x1, y1]] | true, text, alpha}
//   {pill: "2:41", at: <where>, fraction, tone}    {text: "…", at: <where>, tone, font, anchor, width}
// anchor: how the thing's box sits on its place, l/m/r then t/m/b ("lt": its top left corner there).

#include <openrts/dispatch/blocks.hpp>

#include <algorithm>

namespace openrts::dispatch {

using core::json5::Value;

namespace {

std::string text(const Value& o, const char* key) {
    const auto* v = o.find(key);
    return v && v->is_string() ? v->string : std::string();
}
double number(const Value& o, const char* key, const double fallback) {
    const auto* v = o.find(key);
    return v && v->is_number() ? v->number : fallback;
}
float real(const Value& o, const char* key, const float fallback = 0.0f) {
    return static_cast<float>(number(o, key, fallback));
}
bool flag(const Value& o, const char* key, const bool fallback = false) {
    const auto* v = o.find(key);
    return v && v->is_boolean() ? v->boolean : fallback;
}
const std::vector<Value>& list(const Value& o, const char* key) {
    static const std::vector<Value> none;
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_array() ? v->items : none;
}
const std::vector<Value>& items_of(const Value* v) {
    static const std::vector<Value> none;
    return v && v->is_array() ? v->items : none;
}
std::string string_of(const Value& v) {
    if (v.is_string()) return v.string;
    if (v.is_number()) {
        const auto whole = static_cast<long long>(v.number);
        return static_cast<double>(whole) == v.number ? std::to_string(whole) : std::to_string(v.number);
    }
    return {};
}

bool is_point(const Value& v) {
    return v.is_array() && v.items.size() == 2 && v.items[0].is_number() && v.items[1].is_number();
}
diagram::Point point_of(const Value& v) {
    return {v.items[0].number, v.items[1].number};
}

std::vector<std::string> strings(const Value& o, const char* key) {
    std::vector<std::string> out;
    for (const auto& v : list(o, key)) out.push_back(string_of(v));
    return out;
}

// <where>: an object, a list of objects, a point or a list of points.
void where(const Value* v, std::vector<diagram::Pick>& objects, std::vector<diagram::Point>& points) {
    if (!v || !v->is_array() || v->items.empty()) return;
    if (const auto pick = pick_from(v)) {
        objects.push_back(*pick);
        return;
    }
    if (is_point(*v)) {
        points.push_back(point_of(*v));
        return;
    }
    for (const auto& item : v->items) {
        if (const auto pick = pick_from(&item)) objects.push_back(*pick);
        else if (is_point(item)) points.push_back(point_of(item));
    }
}

Overlay overlay_from(const Value& o) {
    Overlay out;
    out.tone = Tone::error;
    static constexpr const char* kinds[] = {"frame", "ring", "mark", "note", "label", "leader", "line", "glow", "cursor", "dim", "pill", "text"};
    const Value* main = nullptr;
    for (const char* k : kinds)
        if (const auto* v = o.find(k)) {
            out.kind = k;
            main = v;
            break;
        }
    if (const auto* t = o.find("tone"); t && t->is_string()) {
        out.tone = tone_from(t->string);
        out.toned = true;
    } else if (out.kind == "label" || out.kind == "text" || out.kind == "leader") out.tone = Tone::normal;
    else if (out.kind == "note") out.tone = Tone::info;
    else if (out.kind == "pill") out.tone = Tone::release;
    else if (out.kind == "glow") out.tone = Tone::info;
    out.corner = text(o, "corner");
    if (out.corner.empty()) out.corner = "c";
    out.dx = real(o, "dx");
    out.dy = real(o, "dy");
    out.dash = flag(o, "dash");
    out.pad = real(o, "pad", 2.0f);
    out.width = real(o, "width", real(o, "radius"));
    out.fraction = real(o, "fraction", real(o, "alpha"));
    out.number = static_cast<int>(number(o, "number", 0.0));
    out.font = text(o, "font");
    out.anchor = text(o, "anchor");
    if (out.anchor.empty()) out.anchor = "mm";
    if (out.kind == "frame" || out.kind == "ring" || out.kind == "leader" || out.kind == "cursor" || out.kind == "line" || out.kind == "glow" ||
        out.kind == "dim") {
        where(main, out.objects, out.points);
        out.text = text(o, "text");
    } else {
        if (main && main->is_number()) out.number = static_cast<int>(main->number);
        else if (main) out.text = string_of(*main);
        where(o.find("at"), out.objects, out.points);
    }
    if (out.kind == "note") {
        out.title = out.text;
        out.text.clear();
        for (const auto& line : list(o, "lines")) {
            if (line.is_string()) out.lines.emplace_back(line.string, Tone::normal);
            else if (line.is_array() && !line.items.empty())
                out.lines.emplace_back(string_of(line.items[0]), line.items.size() > 1 ? tone_from(string_of(line.items[1])) : Tone::normal);
        }
    }
    if (const auto* to = o.find("to")) {
        if (const auto pick = pick_from(to)) out.to = *pick;
        else if (is_point(*to)) {
            if (out.points.empty()) out.points.push_back({0.0, 0.0});
            out.points.resize(1);
            out.points.push_back(point_of(*to));
        }
    }
    return out;
}

MenuItem menu_item_from(const Value& v) {
    MenuItem item;
    if (v.is_string()) {
        if (v.string == "-") item.separator = true;
        else item.text = v.string;
        return item;
    }
    item.text = text(v, "text");
    item.key = text(v, "key");
    item.reason = text(v, "reason");
    item.icon = text(v, "icon");
    item.action = text(v, "action");
    item.disabled = flag(v, "disabled");
    item.responsible = flag(v, "responsible");
    item.hovered = flag(v, "hovered");
    item.submenu = flag(v, "submenu");
    item.separator = flag(v, "separator");
    return item;
}

Node node_from(const Value& v) {
    Node node;
    if (v.is_string()) {
        node.text = v.string;
        return node;
    }
    node.text = text(v, "text");
    node.icon = text(v, "icon");
    node.tone = tone_from(text(v, "tone"));
    node.open = flag(v, "open", true);
    node.selected = flag(v, "selected");
    node.bold = flag(v, "bold");
    for (const auto& child : list(v, "children")) node.children.push_back(node_from(child));
    return node;
}

std::vector<Item> cell_from(const Value& v) {
    if (v.is_array()) return items_from(&v);
    if (v.is_null()) return {};
    return {item_from(v)};
}

Row row_from(const Value& v) {
    Row row;
    const Value* cells = &v;
    if (v.is_object()) {
        cells = v.find("cells");
        row.tone = tone_from(text(v, "tone"));
        row.fill = text(v, "fill");
        row.selected = flag(v, "selected");
        row.outline = flag(v, "outline");
        row.dim = flag(v, "dim");
        row.height = real(v, "height");
        row.action = text(v, "action");
    }
    for (const auto& cell : items_of(cells)) row.cells.push_back(cell_from(cell));
    return row;
}

Column column_from(const Value& v) {
    Column column;
    if (v.is_string()) {
        column.title = v.string;
        return column;
    }
    column.title = text(v, "title");
    column.width = real(v, "width");
    column.weight = real(v, "weight", 1.0f);
    const auto align = text(v, "align");
    if (!align.empty()) column.align = align[0];
    return column;
}

} // namespace

Tone tone_from(const std::string_view name) {
    static constexpr std::pair<std::string_view, Tone> tones[] = {
        {"ok", Tone::ok},           {"warn", Tone::warn},       {"error", Tone::error},     {"info", Tone::info},
        {"neutral", Tone::neutral}, {"disabled", Tone::disabled}, {"dim", Tone::disabled},  {"moving", Tone::moving},
        {"blocked", Tone::blocked}, {"local", Tone::local},     {"nodata", Tone::nodata},   {"release", Tone::release},
        {"preview", Tone::preview}, {"callout", Tone::callout}, {"route", Tone::route},     {"shunt", Tone::shunt},
    };
    for (const auto& [key, tone] : tones)
        if (key == name) return tone;
    return Tone::normal;
}

Chip chip_from(const Value& value) {
    if (value.is_string()) return {value.string, Tone::neutral, {}};
    Chip chip{text(value, "text"), tone_from(text(value, "tone")), text(value, "icon")};
    if (value.find("tone") == nullptr) chip.tone = Tone::neutral;
    return chip;
}

std::optional<diagram::Pick> pick_from(const Value* v) {
    if (!v || !v->is_array() || v->items.size() != 2 || !v->items[0].is_string()) return std::nullopt;
    const auto& kind = v->items[0].string;
    diagram::Pick pick;
    pick.key = string_of(v->items[1]);
    if (kind == "signal") pick.kind = diagram::PickKind::signal;
    else if (kind == "switch") pick.kind = diagram::PickKind::switch_;
    else if (kind == "section") pick.kind = diagram::PickKind::section;
    else if (kind == "train") pick.kind = diagram::PickKind::train;
    else if (kind == "variant") pick.kind = diagram::PickKind::variant;
    else if (kind == "crossing") pick.kind = diagram::PickKind::crossing;
    else return std::nullopt;
    return pick;
}

diagram::TrainTag train_from(const Value& o) {
    diagram::TrainTag t;
    if (const auto* n = o.find("number")) t.number = string_of(*n);
    t.section = text(o, "section");
    t.dir = static_cast<int>(number(o, "dir", 0.0));
    t.kind = diagram::train_kind_from(text(o, "kind")).value_or(diagram::TrainKind::other);
    if (const auto* x = o.find("x"); x && x->is_number()) t.x = x->number;
    const auto side = text(o, "side");
    t.side = side == "above" ? -1 : side == "below" ? +1 : 0;
    t.delay = text(o, "delay");
    t.selected = flag(o, "selected");
    if (const auto* v = o.find("occupy"); v && v->is_boolean()) t.occupies = v->boolean;
    return t;
}

Item item_from(const Value& v) {
    Item item;
    if (v.is_string()) {
        if (v.string == "->") item.kind = "right";
        else item.text = v.string;
        return item;
    }
    if (v.is_number()) {
        item.text = string_of(v);
        return item;
    }
    if (!v.is_object()) return item;
    static constexpr const char* kinds[] = {"chip",     "button",    "toggle", "radio", "check", "combo", "input", "slider", "segment",
                                            "progress", "countdown", "lamp",   "icon",  "mark",  "key",   "gap",   "train",  "right"};
    const Value* main = v.find("text");
    for (const char* k : kinds)
        if (const auto* m = v.find(k)) {
            item.kind = k;
            main = m;
            break;
        }
    if (main && (main->is_string() || (main->is_number() && item.kind == "text"))) item.text = string_of(*main);
    item.sub = text(v, "sub");
    item.key = text(v, "key");
    item.icon = text(v, "icon");
    item.action = text(v, "action");
    item.font = text(v, "font");
    item.tone = tone_from(text(v, "tone"));
    item.width = real(v, "width");
    item.height = real(v, "height");
    item.fraction = real(v, "fraction");
    item.on = flag(v, "on");
    item.disabled = flag(v, "disabled");
    item.chosen = flag(v, "chosen");
    item.responsible = flag(v, "responsible");
    item.dim = flag(v, "dim");
    item.wrap = flag(v, "wrap");
    item.flashing = flag(v, "flashing");
    item.fill = text(v, "fill");
    item.options = strings(v, "options");
    item.selected = static_cast<int>(number(v, "selected", -1.0));
    const std::string& k = item.kind;
    if (k == "chip") {
        if (v.find("tone") == nullptr) item.tone = Tone::neutral;
    } else if (k == "combo" || k == "slider") {
        item.sub = text(v, "label");
    } else if (k == "input") {
        item.sub = text(v, "hint");
    } else if (k == "segment") {
        item.text.clear();
        item.options.clear();
        for (const auto& o : items_of(main)) item.options.push_back(string_of(o));
    } else if (k == "progress" || k == "countdown") {
        if (main && main->is_number()) item.fraction = static_cast<float>(main->number);
        item.text = text(v, "text");
        if (k == "countdown") item.height = real(v, "size");
    } else if (k == "lamp") {
        item.icon = item.text;
        item.text.clear();
    } else if (k == "icon") {
        item.icon = item.text;
        item.text.clear();
        item.width = real(v, "size");
    } else if (k == "mark") {
        if (main && main->is_number()) item.number = static_cast<int>(main->number);
        item.width = real(v, "size");
    } else if (k == "key") {
        item.key.clear();
    } else if (k == "gap") {
        if (main && main->is_number()) item.width = static_cast<float>(main->number);
    } else if (k == "train") {
        if (main && main->is_object()) item.train = train_from(*main);
    }
    return item;
}

std::vector<Item> items_from(const Value* array) {
    std::vector<Item> out;
    for (const auto& v : items_of(array)) out.push_back(item_from(v));
    return out;
}

Menu menu_from(const Value& value) {
    Menu menu;
    menu.title = text(value, "title");
    menu.width = real(value, "width");
    for (const auto& item : list(value, "items")) menu.items.push_back(menu_item_from(item));
    return menu;
}

std::vector<LegendItem> legend_from(const Value* array) {
    std::vector<LegendItem> out;
    for (const auto& v : items_of(array)) {
        if (!v.is_array() || v.items.size() < 3) continue;
        LegendItem item;
        item.symbol = string_of(v.items[0]);
        if (v.items[1].is_array())
            for (const auto& c : v.items[1].items) item.colours.push_back(string_of(c));
        else if (v.items[1].is_string() && !v.items[1].string.empty()) item.colours.push_back(v.items[1].string);
        item.text = string_of(v.items[2]);
        out.push_back(std::move(item));
    }
    return out;
}

std::vector<Overlay> overlays_from(const Value* array) {
    std::vector<Overlay> out;
    for (const auto& v : items_of(array))
        if (v.is_object()) out.push_back(overlay_from(v));
    return out;
}

std::vector<StretchCells> cells_from(const Value* array) {
    std::vector<StretchCells> out;
    for (const auto& b : items_of(array)) {
        StretchCells cells;
        cells.title = text(b, "title");
        cells.right = flag(b, "right");
        for (const auto& t : list(b, "tracks")) {
            StretchTrack track;
            track.track = text(t, "track");
            track.busy = flag(t, "busy");
            track.dir = static_cast<int>(number(t, "dir", 1.0));
            track.receiving = text(t, "role") != "send";
            track.pending = text(t, "pending");
            track.change_action = text(t, "change");
            track.consent_action = text(t, "consent");
            cells.tracks.push_back(std::move(track));
        }
        out.push_back(std::move(cells));
    }
    return out;
}

void live_state_from(const Value& st, const diagram::Layout* layout, diagram::LiveState& s) {
    if (!st.is_object()) return;
    // A route: its name in the layout's table, or {path: [[x, y], …], shunting, switches: {"5": "minus"}}.
    const auto route_of = [&](const Value& r, const bool set_switches) -> std::optional<diagram::RouteState> {
        if (r.is_string()) {
            const auto* route = layout ? layout->find_route(r.string) : nullptr;
            if (!route) return std::nullopt;
            if (set_switches)
                for (const auto& [number_, branch] : route->switches) {
                    auto& sw = s.switches[number_];
                    sw.position = branch == diagram::Branch::minus ? diagram::SwitchPosition::minus : diagram::SwitchPosition::plus;
                    sw.in_route = true;
                }
            return diagram::RouteState{route->shunting, route->path};
        }
        if (!r.is_object()) return std::nullopt;
        diagram::RouteState route;
        route.shunting = flag(r, "shunting");
        for (const auto& p : list(r, "path"))
            if (is_point(p)) route.path.push_back(point_of(p));
        if (set_switches)
            if (const auto* sw = r.find("switches"); sw && sw->is_object())
                for (const auto& [number_, v] : sw->members) {
                    auto& state = s.switches[number_];
                    state.position = diagram::switch_position_from(string_of(v)).value_or(state.position);
                    state.in_route = true;
                }
        return route;
    };
    for (const auto& r : list(st, "routes"))
        if (auto route = route_of(r, true)) s.routes.push_back(std::move(*route));
    for (const auto& r : list(st, "queued"))
        if (auto route = route_of(r, false)) s.queued.push_back(std::move(*route));
    for (const auto& r : list(st, "preview"))
        if (auto route = route_of(r, false)) s.preview.push_back(std::move(*route));
    if (const auto* sw = st.find("switches"); sw && sw->is_object())
        for (const auto& [number_, v] : sw->members) {
            auto& state = s.switches[number_];
            if (v.is_string()) {
                state.position = diagram::switch_position_from(v.string).value_or(state.position);
            } else if (v.is_object()) {
                state.position = diagram::switch_position_from(text(v, "pos")).value_or(state.position);
                state.blocked = flag(v, "blocked");
                state.local = flag(v, "local");
                state.shared = flag(v, "shared");
            }
        }
    if (const auto* sg = st.find("signals"); sg && sg->is_object())
        for (const auto& [name, v] : sg->members) {
            auto& state = s.signals[name];
            if (v.is_string()) state.aspect = diagram::aspect_from(v.string);
            else if (v.is_object()) {
                state.aspect = diagram::aspect_from(text(v, "aspect"));
                state.blocked = flag(v, "blocked");
            }
        }
    for (const auto& o : list(st, "occupied")) s.occupied.insert(string_of(o));
    for (const auto& o : list(st, "nodata")) s.nodata.insert(string_of(o));
    s.nodata_all = flag(st, "nodata_all");
    for (const auto& t : list(st, "trains"))
        if (t.is_object()) s.trains.push_back(train_from(t));
    for (const auto& p : list(st, "selected"))
        if (const auto pick = pick_from(&p)) s.selected.push_back(*pick);
    if (const auto* rel = st.find("release"); rel && rel->is_object())
        for (const auto& [section, v] : rel->members) {
            diagram::Release r;
            if (v.is_string()) r.left = v.string;
            else if (v.is_object()) {
                r.left = text(v, "left");
                r.fraction = real(v, "fraction", 0.5f);
                if (const auto* t = v.find("timer"); t && t->is_boolean()) r.timer = t->boolean;
                if (const auto* at = v.find("at"); at && at->is_array() && at->items.size() >= 2)
                    r.at = diagram::Point{at->items[0].number, at->items[1].number};
            }
            s.release[section] = r;
        }
    if (const auto* sd = st.find("stretch_dir"); sd && sd->is_object())
        for (const auto& [side, tracks] : sd->members)
            if (tracks.is_object())
                for (const auto& [track, d] : tracks.members)
                    if (d.is_number()) s.stretch_dir[side][track] = static_cast<int>(d.number);
    if (const auto* c = st.find("candidates"); c && c->is_object()) {
        for (const auto& n : list(*c, "signals")) s.candidate_signals.insert(string_of(n));
        for (const auto& n : list(*c, "tracks")) s.candidate_tracks.insert(string_of(n));
    }
    for (const auto& j : list(st, "foul_joints"))
        if (is_point(j)) s.foul_joints.push_back(point_of(j));
}

std::shared_ptr<DiagramView> diagram_from(const Value& value) {
    auto view = std::make_shared<DiagramView>();
    if (!value.is_object()) return view;
    view->station = text(value, "station");
    if (const auto* v = value.find("view"); v && v->is_array() && v->items.size() == 4)
        view->view = std::array<double, 4>{v->items[0].number, v->items[1].number, v->items[2].number, v->items[3].number};
    view->yscale = real(value, "yscale", 1.0f);
    view->section_names = flag(value, "section_names", true);
    view->track_numbers = flag(value, "track_numbers", true);
    view->stretches = flag(value, "stretches", true);
    view->platforms = flag(value, "platforms", true);
    view->stretch_arrows = flag(value, "stretch_arrows", true);
    view->train_numbers = flag(value, "train_numbers", true);
    view->frame = flag(value, "frame");
    view->overlays = overlays_from(value.find("overlays"));
    // The state is read once the layout is known (routes by name need it).
    if (const auto* st = value.find("state"); st && st->is_object()) view->pending_state = std::make_shared<const Value>(*st);
    return view;
}

Block block_from(const Value& v) {
    Block b;
    if (v.is_string()) {
        b.text = v.string;
        return b;
    }
    if (!v.is_object()) return b;
    // «legend» before «columns»: a legend has a `columns` key of its own.
    static constexpr const char* kinds[] = {"title",  "props",   "heading", "row",    "buttons", "table",    "tree",  "card",
                                            "child",  "legend",  "columns", "group",  "banner",  "lights",   "reasons", "timer",
                                            "progress", "diagram", "cells",  "menu",   "tabs",      "os_title",  "menu_bar", "status_line",
                                            "separator", "spacer", "text"};
    const Value* main = nullptr;
    if (const auto* own = v.find("kind"); own && own->is_string()) {
        b.kind = own->string;
        b.data = std::make_shared<const Value>(v);
    } else {
        for (const char* name : kinds)
            if (const auto* m = v.find(name)) {
                b.kind = name;
                main = m;
                break;
            }
    }
    b.id = text(v, "id");
    b.tone = tone_from(text(v, "tone"));
    b.dim = flag(v, "dim");
    b.disabled = flag(v, "disabled");
    b.width = real(v, "width");
    b.height = real(v, "height");
    b.font = text(v, "font");
    b.icon = text(v, "icon");
    b.sub = text(v, "sub");
    b.lead = text(v, "lead");
    b.selected = flag(v, "selected");
    b.border = flag(v, "border", true);
    b.borders = flag(v, "borders", true);
    b.fraction = real(v, "fraction");
    if (main && main->is_string()) b.text = main->string;
    const std::string& k = b.kind;
    if (k == "title") {
        if (const auto* c = v.find("chip")) b.chip = chip_from(*c);
    } else if (k == "props") {
        b.label_width = real(v, "label_width", 112.0f);
        for (const auto& p : items_of(main)) {
            if (p.is_array() && p.items.size() >= 2)
                b.properties.push_back({string_of(p.items[0]), string_of(p.items[1]), p.items.size() > 2 ? tone_from(string_of(p.items[2])) : Tone::normal});
            else if (p.is_object()) b.properties.push_back({text(p, "label"), text(p, "value"), tone_from(text(p, "tone"))});
        }
    } else if (k == "text") {
        b.width = real(v, "indent");
    } else if (k == "row") {
        b.items = items_from(main);
    } else if (k == "buttons") {
        b.items = items_from(main);
        for (auto& item : b.items)
            if (item.kind == "text") item.kind = "button";
        b.per_row = static_cast<int>(number(v, "per_row", 2.0));
    } else if (k == "table") {
        if (main && main->is_object()) {
            for (const auto& c : list(*main, "columns")) b.columns.push_back(column_from(c));
            for (const auto& r : list(*main, "rows")) b.rows.push_back(row_from(r));
            b.header = flag(*main, "header", true);
            b.borders = flag(*main, "borders", true);
        }
    } else if (k == "tree") {
        for (const auto& n : items_of(main)) b.nodes.push_back(node_from(n));
    } else if (k == "card" || k == "child" || k == "group") {
        b.children = blocks_from(main);
    } else if (k == "columns") {
        for (const auto& column : items_of(main)) {
            Block inner;
            inner.kind = "group";
            inner.children = blocks_from(&column);
            b.children.push_back(std::move(inner));
        }
        for (const auto& w : list(v, "widths"))
            if (w.is_number()) b.widths.push_back(static_cast<float>(w.number));
        b.borders = flag(v, "borders", false);
    } else if (k == "banner") {
        b.items = items_from(v.find("items"));
    } else if (k == "legend") {
        b.legend = legend_from(main);
        b.legend_columns = static_cast<int>(number(v, "columns", 0.0));
    } else if (k == "lights") {
        b.lenses = b.text;
        for (const auto& i : list(v, "lit"))
            if (i.is_number()) b.lit.insert(static_cast<int>(i.number));
        for (const auto& i : list(v, "flashing"))
            if (i.is_number()) b.flashing.insert(static_cast<int>(i.number));
        b.lens_texts = strings(v, "texts");
        b.width = real(v, "radius");
    } else if (k == "reasons") {
        for (const auto& r : items_of(main)) {
            Row row;
            if (r.is_string()) row.cells.push_back({item_from(r)});
            else if (r.is_array())
                for (const auto& cell : r.items) row.cells.push_back(cell_from(cell));
            else if (r.is_object()) row = row_from(r);
            b.rows.push_back(std::move(row));
        }
    } else if (k == "os_title") {
        // os_title: "the program window's title", scale: 1.5
        if (main && main->is_string()) b.text = main->string;
        b.fraction = real(v, "scale");
    } else if (k == "menu_bar") {
        // menu_bar: ["Файл", …], right: "what stands at its right end" (tone: its colour)
        b.items = items_from(main);
        b.sub = text(v, "right");
    } else if (k == "status_line") {
        // status_line: [{text, tone} | "text", "->", …]: after "->" from the right edge
        b.items = items_from(main);
    } else if (k == "tabs") {
        // tabs: ["title" | {title, blocks, close}], active: 0
        for (const auto& t : items_of(main)) {
            Block page;
            page.kind = "group";
            if (t.is_string()) {
                page.text = t.string;
            } else if (t.is_object()) {
                page.text = text(t, "title");
                page.children = blocks_from(t.find("blocks"));
                page.selected = flag(t, "close");
            }
            b.children.push_back(std::move(page));
        }
        b.active = static_cast<int>(number(v, "active", 0.0));
    } else if (k == "timer") {
        b.width = real(v, "radius");
        // lamp: "white": a lamp held lit in that colour instead of the pie (an invitation's light).
        if (const auto lamp = text(v, "lamp"); !lamp.empty()) {
            b.icon = "lamp";
            b.lenses = lamp;
        }
    } else if (k == "progress") {
        if (main && main->is_number()) b.fraction = static_cast<float>(main->number);
        b.text = text(v, "text");
    } else if (k == "diagram") {
        if (main) b.diagram = diagram_from(*main);
    } else if (k == "cells") {
        b.cells = cells_from(main);
    } else if (k == "menu") {
        if (main) b.menu = std::make_shared<Menu>(menu_from(*main));
    } else if (k == "spacer") {
        if (main && main->is_number()) b.height = static_cast<float>(main->number);
    }
    return b;
}

std::vector<Block> blocks_from(const Value* array) {
    std::vector<Block> out;
    for (const auto& v : items_of(array)) out.push_back(block_from(v));
    return out;
}

} // namespace openrts::dispatch
