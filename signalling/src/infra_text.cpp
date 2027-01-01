// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The infrastructure as a text's value (include/openrts/signalling/canonical.hpp): what a real
// route's console is sent instead of the files it would build the graph from. Rows of numbers,
// -1 for «none»: the nodes, edges, sections, switches, signals, stations and stretches; the
// routes and the links found with them are found again where it is read (find_routes), by the
// search's limits sent along, and the hash says whether both ends found the same.

#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/variants.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>

namespace openrts::signalling {

namespace {

using core::json5::Value;
using ui::tr;
using ui::trf;

template <class Id> [[nodiscard]] Value id_value(const Id id) {
    return canon::number(id == Id::none ? -1.0 : static_cast<double>(ix(id)));
}
[[nodiscard]] Value edge_value(const std::uint32_t e) {
    return canon::number(e == no_edge ? -1.0 : static_cast<double>(e));
}
template <class Id> [[nodiscard]] Value ids_value(const std::vector<Id>& ids) {
    Value v = canon::array();
    for (const auto id : ids) v.items.push_back(id_value(id));
    return v;
}
[[nodiscard]] Value texts_value(const std::vector<std::string>& texts) {
    Value v = canon::array();
    for (const auto& t : texts) v.items.push_back(canon::text(t));
    return v;
}

// A row read: its cells in order, `ok` false once one is missing or of another kind.
struct Row {
    const Value& v;
    std::size_t at = 0;
    bool ok = true;
    explicit Row(const Value& value) : v(value), ok(value.is_array()) {}
    [[nodiscard]] const Value* next() {
        if (!ok || at >= v.items.size()) {
            ok = false;
            return nullptr;
        }
        return &v.items[at++];
    }
    [[nodiscard]] double number() {
        const auto* c = next();
        if (!c || !c->is_number()) {
            ok = false;
            return 0.0;
        }
        return c->number;
    }
    [[nodiscard]] std::int64_t whole() { return static_cast<std::int64_t>(std::llround(number())); }
    [[nodiscard]] std::string text() {
        const auto* c = next();
        if (!c || !c->is_string()) {
            ok = false;
            return {};
        }
        return c->string;
    }
    template <class Id> [[nodiscard]] Id id(const std::size_t limit) {
        const auto n = whole();
        if (n < 0) return Id::none;
        if (static_cast<std::size_t>(n) >= limit) ok = false;
        return static_cast<Id>(n);
    }
    [[nodiscard]] std::uint32_t edge(const std::size_t limit) {
        const auto n = whole();
        if (n < 0) return no_edge;
        if (static_cast<std::size_t>(n) >= limit) ok = false;
        return static_cast<std::uint32_t>(n);
    }
    template <class Id> [[nodiscard]] std::vector<Id> ids(const std::size_t limit) {
        std::vector<Id> out;
        const auto* c = next();
        if (!c || !c->is_array()) {
            ok = false;
            return out;
        }
        for (const auto& item : c->items) {
            if (!item.is_number() || item.number < 0 || static_cast<std::size_t>(item.number) >= limit) {
                ok = false;
                break;
            }
            out.push_back(static_cast<Id>(static_cast<std::size_t>(item.number)));
        }
        return out;
    }
    [[nodiscard]] std::vector<std::string> texts() {
        std::vector<std::string> out;
        const auto* c = next();
        if (!c || !c->is_array()) {
            ok = false;
            return out;
        }
        for (const auto& item : c->items) {
            if (!item.is_string()) ok = false;
            else out.push_back(item.string);
        }
        return out;
    }
};

[[nodiscard]] Value settings_row(const std::vector<SwitchSetting>& way) { // two cells a switch
    Value v = canon::array();
    for (const auto& w : way) {
        v.items.push_back(id_value(w.sw));
        v.items.push_back(canon::number(w.minus ? 1 : 0));
    }
    return v;
}
[[nodiscard]] Value hump_value(const Hump& h) {
    Value v = canon::object();
    Value whole = canon::array();
    whole.items = {id_value(h.station), canon::number(h.dir), id_value(h.head), id_value(h.gate)};
    canon::put(v, "hump", std::move(whole));
    Value approaches = canon::array();
    for (const auto& a : h.approaches) {
        Value r = canon::array();
        r.items = {canon::text(a.track), id_value(a.section), id_value(a.signal), id_value(a.pull_up), canon::number(a.lights), ids_value(a.along), settings_row(a.way), ids_value(a.sections)};
        approaches.items.push_back(std::move(r));
    }
    canon::put(v, "approaches", std::move(approaches));
    Value tracks = canon::array();
    for (const auto& t : h.tracks) {
        Value r = canon::array();
        r.items = {canon::text(t.number), id_value(t.section), settings_row(t.way)};
        tracks.items.push_back(std::move(r));
    }
    canon::put(v, "tracks", std::move(tracks));
    Value brakes = canon::array();
    for (const auto& b : h.brakes) {
        Value ids = canon::array(), over = canon::array();
        for (const auto id : b.retarders) ids.items.push_back(canon::number(id));
        for (const auto t : b.tracks) over.items.push_back(canon::number(t));
        Value r = canon::array();
        r.items = {canon::number(b.position), std::move(ids), id_value(b.section), std::move(over), canon::number(b.force), canon::number(b.held ? 1 : 0)};
        if (b.rest) r.items.push_back(canon::number(1));
        brakes.items.push_back(std::move(r));
    }
    canon::put(v, "brakes", std::move(brakes));
    canon::put(v, "tree", ids_value(h.tree));
    canon::put(v, "switches", ids_value(h.switches));
    canon::put(v, "signals", ids_value(h.signals));
    canon::put(v, "sections", ids_value(h.sections));
    Value air = canon::array();
    air.items = {canon::number(h.air.starts), canon::number(h.air.full), canon::number(h.air.closes), canon::number(h.air.lift), canon::number(h.air.refill)};
    canon::put(v, "air", std::move(air));
    return v;
}

// A group signal: the mast, then a row for each of its tracks. What its ways have on them the reader finds itself.
[[nodiscard]] Value group_value(const GroupSignal& g) {
    Value ways = canon::array();
    for (const auto& w : g.ways) {
        Value over = canon::array(); // two cells a switch: it, and 1 minus + 2 a flank one
        for (const auto& s : w.switches) {
            over.items.push_back(id_value(s.sw));
            over.items.push_back(canon::number((s.minus ? 1 : 0) + (s.flank ? 2 : 0)));
        }
        Value path = canon::array();
        for (const auto e : w.path) path.items.push_back(canon::number(e));
        Value r = canon::array();
        r.items = {id_value(w.track), canon::number(w.dir), canon::number((w.train ? 1 : 0) + (w.shunting ? 2 : 0)), ids_value(w.sections), std::move(over), std::move(path)};
        ways.items.push_back(std::move(r));
    }
    Value v = canon::array();
    v.items = {id_value(g.signal), std::move(ways)};
    return v;
}

[[nodiscard]] std::size_t count_of(const Value& root, const char* key) {
    const auto* v = root.find(key);
    return v && v->is_array() ? v->items.size() : 0;
}

} // namespace

Value infrastructure_value(const Infrastructure& in, const RouteSearch& search) {
    Value root = canon::object();
    {
        Value v = canon::array();
        for (const double n : {static_cast<double>(search.max_edges), static_cast<double>(search.max_variants), static_cast<double>(search.variant_slack),
                               static_cast<double>(search.max_visits), static_cast<double>(search.max_crossover_mm), search.open_ends ? 1.0 : 0.0})
            v.items.push_back(canon::number(n));
        canon::put(root, "search", std::move(v));
    }
    Value nodes = canon::array();
    for (const auto& n : in.nodes) {
        Value r = canon::array();
        r.items = {id_value(n.station), canon::number(n.x), canon::number(n.y), canon::number(static_cast<double>(n.at_mm)), edge_value(n.odd[0]),
                   edge_value(n.odd[1]), edge_value(n.even[0]), edge_value(n.even[1]), id_value(n.sw)};
        nodes.items.push_back(std::move(r));
    }
    canon::put(root, "nodes", std::move(nodes));
    Value edges = canon::array();
    for (const auto& e : in.edges) {
        Value r = canon::array();
        r.items = {canon::number(e.a), canon::number(e.b), canon::number(e.length_mm), id_value(e.section)};
        edges.items.push_back(std::move(r));
    }
    canon::put(root, "edges", std::move(edges));
    Value sections = canon::array();
    for (const auto& s : in.sections) {
        Value list = canon::array();
        for (const auto e : s.edges) list.items.push_back(edge_value(e));
        Value r = canon::array();
        r.items = {canon::text(s.key), canon::text(s.name), canon::number(static_cast<double>(s.kind)), std::move(list), ids_value(s.switches),
                   id_value(s.station), id_value(s.stretch), canon::number(s.stretch_track), canon::text(s.track), texts_value(s.also)};
        sections.items.push_back(std::move(r));
    }
    canon::put(root, "sections", std::move(sections));
    Value switches = canon::array();
    for (const auto& w : in.switches) {
        Value r = canon::array();
        r.items = {canon::text(w.key), canon::text(w.number), canon::number(w.node), edge_value(w.stem), edge_value(w.plus), edge_value(w.minus),
                   id_value(w.section), id_value(w.station)};
        switches.items.push_back(std::move(r));
    }
    canon::put(root, "switches", std::move(switches));
    Value signals = canon::array();
    for (const auto& s : in.signals) {
        Value r = canon::array();
        r.items = {canon::text(s.key), canon::text(s.name), canon::number(s.node), canon::number(s.dir), canon::number(static_cast<double>(s.kind)),
                   canon::number(s.wrong_track ? 1 : 0), canon::number(s.als_only ? 1 : 0), canon::text(s.lenses), id_value(s.station),
                   id_value(s.stretch), canon::number(s.stretch_track)};
        signals.items.push_back(std::move(r));
    }
    canon::put(root, "signals", std::move(signals));
    Value stations = canon::array();
    for (const auto& s : in.stations) {
        Value tracks = canon::array();
        for (const auto& t : s.tracks) {
            Value track = canon::array();
            track.items = {canon::text(t.number), id_value(t.section)};
            tracks.items.push_back(std::move(track));
        }
        Value r = canon::array();
        r.items = {canon::text(s.name), ids_value(s.sections), ids_value(s.switches), ids_value(s.signals), std::move(tracks), id_value(s.left),
                   id_value(s.right), canon::number(static_cast<double>(s.at_mm))};
        stations.items.push_back(std::move(r));
    }
    canon::put(root, "stations", std::move(stations));
    Value stretches = canon::array();
    for (const auto& s : in.stretches) {
        Value tracks = canon::array();
        for (const auto& t : s.tracks) {
            Value track = canon::array();
            track.items = {canon::text(t.name), canon::number(t.normal_dir), ids_value(t.sections), ids_value(t.signals)};
            // One-way, then semi-automatic: each written only where it or what follows it is set.
            if (t.one_way || t.semi_automatic) track.items.push_back(canon::number(t.one_way ? 1 : 0));
            if (t.semi_automatic) track.items.push_back(canon::number(1));
            tracks.items.push_back(std::move(track));
        }
        Value r = canon::array();
        r.items = {canon::text(s.name), id_value(s.a), id_value(s.b), std::move(tracks)};
        stretches.items.push_back(std::move(r));
    }
    canon::put(root, "stretches", std::move(stretches));
    // The diamond crossings: each side's edges.
    if (!in.crossings.empty()) {
        Value crossings = canon::array();
        for (const auto& c : in.crossings) {
            Value r = canon::array();
            for (const auto& side : c.sides) {
                Value list = canon::array();
                for (const auto e : side) list.items.push_back(edge_value(e));
                r.items.push_back(std::move(list));
            }
            crossings.items.push_back(std::move(r));
        }
        canon::put(root, "crossings", std::move(crossings));
    }
    // The receptions with three yellows: the signal, the part of the track. A program before rules 18
    // passes the word over.
    if (!in.three_yellows.empty()) {
        Value list = canon::array();
        for (const auto& d : in.three_yellows) {
            Value r = canon::array();
            r.items = {id_value(d.signal), id_value(d.part)};
            list.items.push_back(std::move(r));
        }
        canon::put(root, "three_yellows", std::move(list));
    }
    // The signals no block ends at. A program before rules 20 passes the word over.
    if (!in.through.empty()) {
        Value list = canon::array();
        for (const auto id : in.through) list.items.push_back(id_value(id));
        canon::put(root, "through", std::move(list));
    }
    // The masts of the four-aspect blocks. A program before rules 28 passes the word over.
    if (!in.four_aspect.empty()) canon::put(root, "four_aspect", ids_value(in.four_aspect));
    // The tracks trains come to the end of by the database's word alone: the section, the way.
    if (!in.open_tracks.empty()) {
        Value list = canon::array();
        for (const auto& t : in.open_tracks) {
            Value r = canon::array();
            r.items = {id_value(t.track), canon::number(t.dir)};
            list.items.push_back(std::move(r));
        }
        canon::put(root, "open_tracks", std::move(list));
    }
    // The works' tracks: the section, the works (Section::access). A program before rules 24 passes the word over.
    if (std::any_of(in.sections.begin(), in.sections.end(), [](const Section& s) { return !s.access.empty(); })) {
        Value list = canon::array();
        for (std::size_t s = 0; s < in.sections.size(); ++s) {
            if (in.sections[s].access.empty()) continue;
            Value r = canon::array();
            r.items = {id_value(static_cast<SectionId>(s)), canon::text(in.sections[s].access)};
            list.items.push_back(std::move(r));
        }
        canon::put(root, "access", std::move(list));
    }
    // The trap switches: the switch, is its minus the straight way. A program before rules 25 passes the word over.
    if (std::any_of(in.switches.begin(), in.switches.end(), [](const Switch& w) { return w.trap; })) {
        Value list = canon::array();
        for (std::size_t i = 0; i < in.switches.size(); ++i) {
            if (!in.switches[i].trap) continue;
            Value r = canon::array();
            r.items = {id_value(static_cast<SwitchId>(i)), canon::number(in.switches[i].straight_minus ? 1 : 0)};
            list.items.push_back(std::move(r));
        }
        canon::put(root, "traps", std::move(list));
    }
    // The gentle switches. A program before 2026-12-31 passes the word over.
    if (std::any_of(in.switches.begin(), in.switches.end(), [](const Switch& w) { return w.gentle; })) {
        Value list = canon::array();
        for (std::size_t i = 0; i < in.switches.size(); ++i)
            if (in.switches[i].gentle) list.items.push_back(id_value(static_cast<SwitchId>(i)));
        canon::put(root, "gentle", std::move(list));
    }
    // The joints that do not clear: the switch, is it on its minus way, the section past the joint, its first edge, the
    // way out over that. A program before rules 28 passes the word over.
    if (!in.tight.empty()) {
        Value list = canon::array();
        for (const auto& j : in.tight) {
            Value r = canon::array();
            r.items = {id_value(j.sw), canon::number(j.minus ? 1 : 0), id_value(j.section), edge_value(j.edge), canon::number(j.dir)};
            list.items.push_back(std::move(r));
        }
        canon::put(root, "tight", std::move(list));
    }
    // The level crossings: the name, the station, how far before it a train is told of, then an edge and where along
    // it, a pair a track. A program before rules 22 passes the word over.
    if (!in.road_crossings.empty()) {
        Value list = canon::array();
        for (const auto& c : in.road_crossings) {
            Value r = canon::array();
            r.items = {canon::text(c.name), id_value(c.station), canon::number(c.notice_mm)};
            for (const auto& p : c.places) {
                r.items.push_back(edge_value(p.edge));
                r.items.push_back(canon::number(p.at_mm));
            }
            list.items.push_back(std::move(r));
        }
        canon::put(root, "road_crossings", std::move(list));
    }
    // The map's author's rules (AuthorRules), each list only where he has some: the routes by their number in the table,
    // which is found again where this is read. A program before level 13 passes the word over.
    if (!in.author.empty()) {
        Value author = canon::object();
        if (!in.author.routes.empty()) {
            Value list = canon::array();
            for (const auto& of : in.author.routes) {
                Value add = canon::array();
                for (const auto& w : of.add) {
                    add.items.push_back(id_value(w.sw));
                    add.items.push_back(canon::number(w.minus ? 1 : 0));
                }
                Value r = canon::array();
                r.items = {id_value(of.route), canon::number(of.off ? 1 : 0), canon::number(of.speed_kmh), std::move(add), ids_value(of.remove)};
                list.items.push_back(std::move(r));
            }
            canon::put(author, "routes", std::move(list));
        }
        if (!in.author.tracks.empty()) {
            Value list = canon::array();
            for (const auto& of : in.author.tracks) {
                Value r = canon::array();
                r.items = {id_value(of.section), canon::number(of.use)};
                list.items.push_back(std::move(r));
            }
            canon::put(author, "tracks", std::move(list));
        }
        if (!in.author.bans.empty()) {
            Value list = canon::array();
            for (const auto& ban : in.author.bans) {
                Value when = canon::array(); // four cells a condition: what, its object, and two numbers of it
                for (const auto& w : ban.when) {
                    using What = AuthorRules::When::What;
                    when.items.push_back(canon::number(static_cast<double>(w.what)));
                    when.items.push_back(w.what == What::occupied ? id_value(w.section) : w.what == What::position ? id_value(w.sw) : w.what == What::route_set ? id_value(w.route) : id_value(w.stretch));
                    when.items.push_back(canon::number(w.what == What::position ? (w.minus ? 1 : 0) : w.what == What::direction ? w.track : 0));
                    when.items.push_back(canon::number(w.what == What::direction ? w.dir : 0));
                }
                Value r = canon::array();
                r.items = {id_value(ban.signal), id_value(ban.route), canon::text(ban.text), std::move(when)};
                list.items.push_back(std::move(r));
            }
            canon::put(author, "bans", std::move(list));
        }
        canon::put(root, "author", std::move(author));
    }
    // The hump yards (Hump). A program before level 14 passes the word over.
    if (!in.humps.empty()) {
        Value list = canon::array();
        for (const auto& h : in.humps) list.items.push_back(hump_value(h));
        canon::put(root, "humps", std::move(list));
    }
    // The group signals (GroupSignal): the same.
    if (!in.groups.empty()) {
        Value list = canon::array();
        for (const auto& g : in.groups) list.items.push_back(group_value(g));
        canon::put(root, "groups", std::move(list));
    }
    return root;
}

namespace {

[[nodiscard]] std::string bad(const char* what, const std::size_t row) {
    return trf("the line's infrastructure: %s %zu does not read", what, row);
}

// All but the routes and the links found with them.
[[nodiscard]] std::string read_track(const Value& root, Infrastructure& in, RouteSearch& search) {
    if (!root.is_object()) return tr("the line's infrastructure is not an object");
    const std::size_t n_nodes = count_of(root, "nodes"), n_edges = count_of(root, "edges"), n_sections = count_of(root, "sections"),
                      n_switches = count_of(root, "switches"), n_signals = count_of(root, "signals"), n_stations = count_of(root, "stations"),
                      n_stretches = count_of(root, "stretches");
    if (n_nodes == 0 || n_edges == 0 || n_stations == 0) return tr("the line's infrastructure has no track");
    if (const auto* v = root.find("search")) {
        Row r(*v);
        search.max_edges = static_cast<std::uint32_t>(r.whole());
        search.max_variants = static_cast<std::uint32_t>(r.whole());
        search.variant_slack = static_cast<std::uint32_t>(r.whole());
        search.max_visits = static_cast<std::uint32_t>(r.whole());
        search.max_crossover_mm = r.whole();
        search.open_ends = v->items.size() > 5 && r.whole() != 0; // since 2026-12-27
        if (!r.ok) return bad("search", 0);
    }
    std::size_t i = 0;
    for (const auto& item : root.find("nodes")->items) {
        Row r(item);
        Node n;
        n.station = r.id<StationId>(n_stations);
        n.x = r.number();
        n.y = r.number();
        n.at_mm = r.whole();
        n.odd[0] = r.edge(n_edges);
        n.odd[1] = r.edge(n_edges);
        n.even[0] = r.edge(n_edges);
        n.even[1] = r.edge(n_edges);
        n.sw = r.id<SwitchId>(n_switches);
        if (!r.ok) return bad("node", i);
        in.nodes.push_back(n);
        ++i;
    }
    i = 0;
    for (const auto& item : root.find("edges")->items) {
        Row r(item);
        Edge e;
        e.a = r.edge(n_nodes);
        e.b = r.edge(n_nodes);
        e.length_mm = static_cast<std::int32_t>(r.whole());
        e.section = r.id<SectionId>(n_sections);
        if (!r.ok || e.a == no_edge || e.b == no_edge) return bad("edge", i);
        in.edges.push_back(e);
        ++i;
    }
    i = 0;
    if (const auto* list = root.find("sections"); list && list->is_array())
        for (const auto& item : list->items) {
            Row r(item);
            Section s;
            s.key = r.text();
            s.name = r.text();
            const auto kind = r.whole();
            s.edges = r.ids<std::uint32_t>(n_edges);
            s.switches = r.ids<SwitchId>(n_switches);
            s.station = r.id<StationId>(n_stations);
            s.stretch = r.id<StretchId>(n_stretches);
            s.stretch_track = static_cast<std::uint8_t>(r.whole());
            s.track = r.text();
            s.also = r.texts();
            if (!r.ok || kind < 0 || kind > 2) return bad("section", i);
            s.kind = static_cast<SectionKind>(kind);
            in.sections.push_back(std::move(s));
            ++i;
        }
    i = 0;
    if (const auto* list = root.find("switches"); list && list->is_array())
        for (const auto& item : list->items) {
            Row r(item);
            Switch w;
            w.key = r.text();
            w.number = r.text();
            w.node = r.edge(n_nodes);
            w.stem = r.edge(n_edges);
            w.plus = r.edge(n_edges);
            w.minus = r.edge(n_edges);
            w.section = r.id<SectionId>(n_sections);
            w.station = r.id<StationId>(n_stations);
            if (!r.ok || w.node == no_edge) return bad("switch", i);
            in.switches.push_back(std::move(w));
            ++i;
        }
    i = 0;
    if (const auto* list = root.find("signals"); list && list->is_array())
        for (const auto& item : list->items) {
            Row r(item);
            Signal s;
            s.key = r.text();
            s.name = r.text();
            s.node = r.edge(n_nodes);
            s.dir = static_cast<std::int8_t>(r.whole() > 0 ? +1 : -1);
            const auto kind = r.whole();
            s.wrong_track = r.whole() != 0;
            s.als_only = r.whole() != 0;
            s.lenses = r.text();
            s.station = r.id<StationId>(n_stations);
            s.stretch = r.id<StretchId>(n_stretches);
            s.stretch_track = static_cast<std::uint8_t>(r.whole());
            if (!r.ok || s.node == no_edge || kind < 0 || kind > 4) return bad("signal", i);
            s.kind = static_cast<SignalKind>(kind);
            in.signals.push_back(std::move(s));
            ++i;
        }
    i = 0;
    for (const auto& item : root.find("stations")->items) {
        Row r(item);
        Station s;
        s.name = r.text();
        s.sections = r.ids<SectionId>(n_sections);
        s.switches = r.ids<SwitchId>(n_switches);
        s.signals = r.ids<SignalId>(n_signals);
        if (const auto* tracks = r.next(); tracks && tracks->is_array()) {
            for (const auto& t : tracks->items) {
                Row tr_row(t);
                Track track;
                track.number = tr_row.text();
                track.section = tr_row.id<SectionId>(n_sections);
                if (!tr_row.ok) r.ok = false;
                s.tracks.push_back(std::move(track));
            }
        } else {
            r.ok = false;
        }
        s.left = r.id<StretchId>(n_stretches);
        s.right = r.id<StretchId>(n_stretches);
        s.at_mm = r.whole();
        if (!r.ok) return bad("station", i);
        in.stations.push_back(std::move(s));
        ++i;
    }
    i = 0;
    if (const auto* list = root.find("stretches"); list && list->is_array())
        for (const auto& item : list->items) {
            Row r(item);
            Stretch s;
            s.name = r.text();
            s.a = r.id<StationId>(n_stations);
            s.b = r.id<StationId>(n_stations);
            if (const auto* tracks = r.next(); tracks && tracks->is_array()) {
                for (const auto& t : tracks->items) {
                    Row tr_row(t);
                    StretchTrack track;
                    track.name = tr_row.text();
                    track.normal_dir = static_cast<std::int8_t>(tr_row.whole() > 0 ? +1 : -1);
                    track.sections = tr_row.ids<SectionId>(n_sections);
                    track.signals = tr_row.ids<SignalId>(n_signals);
                    if (!tr_row.ok) r.ok = false;
                    const auto said = [&](const std::size_t at) { return tr_row.ok && at < t.items.size() && t.items[at].is_number() && t.items[at].number != 0; };
                    track.one_way = said(tr_row.at);
                    track.semi_automatic = said(tr_row.at + 1);
                    s.tracks.push_back(std::move(track));
                }
            } else {
                r.ok = false;
            }
            if (!r.ok) return bad("stretch", i);
            in.stretches.push_back(std::move(s));
            ++i;
        }
    i = 0;
    if (const auto* list = root.find("crossings"); list && list->is_array())
        for (const auto& item : list->items) {
            Crossing c;
            bool ok = item.is_array() && item.items.size() == 2;
            for (std::size_t k = 0; ok && k < 2; ++k) {
                const auto& side = item.items[k];
                ok = side.is_array() && !side.items.empty();
                for (std::size_t j = 0; ok && j < side.items.size(); ++j) {
                    const auto& v = side.items[j];
                    ok = v.is_number() && v.number >= 0 && v.number < static_cast<double>(n_edges) && std::floor(v.number) == v.number;
                    if (ok) c.sides[k].push_back(static_cast<std::uint32_t>(v.number));
                }
            }
            if (!ok) return bad("crossing", i);
            in.crossings.push_back(std::move(c));
            ++i;
        }
    i = 0;
    if (const auto* list = root.find("three_yellows"); list && list->is_array())
        for (const auto& item : list->items) {
            Row r(item);
            DividedReception d;
            d.signal = r.id<SignalId>(n_signals);
            d.part = r.id<SectionId>(n_sections);
            if (!r.ok || d.signal == SignalId::none || d.part == SectionId::none) return bad("reception with three yellows", i);
            in.three_yellows.push_back(d);
            ++i;
        }
    i = 0;
    if (const auto* list = root.find("through"); list && list->is_array())
        for (const auto& item : list->items) {
            const bool ok = item.is_number() && item.number >= 0 && item.number < static_cast<double>(n_signals) && std::floor(item.number) == item.number;
            if (!ok) return bad("signal no block ends at", i);
            in.through.push_back(static_cast<SignalId>(static_cast<std::uint32_t>(item.number)));
            ++i;
        }
    i = 0;
    if (const auto* list = root.find("four_aspect"); list && list->is_array())
        for (const auto& item : list->items) {
            const bool ok = item.is_number() && item.number >= 0 && item.number < static_cast<double>(n_signals) && std::floor(item.number) == item.number;
            if (!ok) return bad("mast of a four-aspect block", i);
            in.four_aspect.push_back(static_cast<SignalId>(static_cast<std::uint32_t>(item.number)));
            ++i;
        }
    i = 0;
    if (const auto* list = root.find("open_tracks"); list && list->is_array())
        for (const auto& item : list->items) {
            Row r(item);
            OpenTrack t;
            t.track = r.id<SectionId>(n_sections);
            t.dir = r.whole() < 0 ? std::int8_t{-1} : std::int8_t{+1};
            if (!r.ok || t.track == SectionId::none) return bad("open track", i);
            in.open_tracks.push_back(t);
            ++i;
        }
    i = 0;
    if (const auto* list = root.find("access"); list && list->is_array())
        for (const auto& item : list->items) {
            Row r(item);
            const auto id = r.id<SectionId>(n_sections);
            const auto name = r.text();
            if (!r.ok || id == SectionId::none || name.empty()) return bad("access track", i);
            in.sections[ix(id)].access = name;
            ++i;
        }
    i = 0;
    if (const auto* list = root.find("traps"); list && list->is_array())
        for (const auto& item : list->items) {
            Row r(item);
            const auto id = r.id<SwitchId>(n_switches);
            const bool straight_minus = r.whole() != 0;
            if (!r.ok || id == SwitchId::none) return bad("trap switch", i);
            in.switches[ix(id)].trap = true;
            in.switches[ix(id)].straight_minus = straight_minus;
            ++i;
        }
    i = 0;
    if (const auto* list = root.find("gentle"); list && list->is_array())
        for (const auto& item : list->items) {
            Value one = canon::array();
            one.items = {item};
            Row r(one);
            const auto id = r.id<SwitchId>(n_switches);
            if (!r.ok || id == SwitchId::none) return bad("gentle switch", i);
            in.switches[ix(id)].gentle = true;
            ++i;
        }
    i = 0;
    if (const auto* list = root.find("tight"); list && list->is_array())
        for (const auto& item : list->items) {
            Row r(item);
            TightJoint j;
            j.sw = r.id<SwitchId>(n_switches);
            j.minus = r.whole() != 0;
            j.section = r.id<SectionId>(n_sections);
            j.edge = r.edge(n_edges);
            j.dir = r.whole() < 0 ? std::int8_t{-1} : std::int8_t{+1};
            if (!r.ok || j.sw == SwitchId::none || j.section == SectionId::none || j.edge == no_edge) return bad("joint that does not clear", i);
            in.tight.push_back(j);
            ++i;
        }
    i = 0;
    if (const auto* list = root.find("road_crossings"); list && list->is_array())
        for (const auto& item : list->items) {
            Row r(item);
            RoadCrossing c;
            c.name = r.text();
            c.station = r.id<StationId>(n_stations);
            c.notice_mm = static_cast<std::int32_t>(std::clamp<std::int64_t>(r.whole(), 0, 100000000));
            while (r.ok && r.at < item.items.size()) {
                RoadCrossing::Place p;
                p.edge = r.edge(n_edges);
                const auto at = r.whole();
                if (p.edge == no_edge || at < 0 || (r.ok && at > in.edges[p.edge].length_mm)) r.ok = false;
                p.at_mm = static_cast<std::int32_t>(at);
                c.places.push_back(p);
            }
            if (!r.ok) return bad("level crossing", i);
            in.road_crossings.push_back(std::move(c));
            ++i;
        }
    return {};
}

// The hump yards.
[[nodiscard]] std::string read_humps(const Value& root, Infrastructure& in) {
    const auto* list = root.find("humps");
    if (!list || !list->is_array()) return {};
    std::vector<Hump> humps;
    const auto way = [&](Row& r) {
        std::vector<SwitchSetting> out;
        const auto* cells = r.next();
        if (!cells || !cells->is_array() || cells->items.size() % 2 != 0) {
            r.ok = false;
            return out;
        }
        Row w(*cells);
        while (w.ok && w.at < cells->items.size()) {
            SwitchSetting set;
            set.sw = w.id<SwitchId>(in.switches.size());
            set.minus = w.whole() != 0;
            if (set.sw == SwitchId::none) w.ok = false;
            out.push_back(set);
        }
        r.ok = r.ok && w.ok;
        return out;
    };
    std::size_t i = 0;
    for (const auto& item : list->items) {
        Hump h;
        bool ok = item.is_object();
        const auto rows = [&](const char* key, const auto& read) {
            const auto* rows_of = ok ? item.find(key) : nullptr;
            if (!rows_of || !rows_of->is_array()) {
                ok = false;
                return;
            }
            for (const auto& row : rows_of->items) {
                Row r(row);
                read(r);
                ok = ok && r.ok;
            }
        };
        const auto cells = [&](const char* key) -> const Value& {
            static const Value none = canon::array();
            const auto* v = item.is_object() ? item.find(key) : nullptr;
            return v ? *v : none;
        };
        {
            Row r(cells("hump"));
            h.station = r.id<StationId>(in.stations.size());
            h.dir = r.whole() < 0 ? std::int8_t{-1} : std::int8_t{+1};
            h.head = r.id<SwitchId>(in.switches.size());
            h.gate = r.id<SectionId>(in.sections.size());
            ok = ok && r.ok && h.station != StationId::none && h.head != SwitchId::none && h.gate != SectionId::none;
        }
        rows("approaches", [&](Row& r) {
            Hump::Approach a;
            a.track = r.text();
            a.section = r.id<SectionId>(in.sections.size());
            a.signal = r.id<SignalId>(in.signals.size());
            a.pull_up = r.id<SignalId>(in.signals.size());
            a.lights = static_cast<std::uint8_t>(r.whole());
            a.along = r.ids<SignalId>(in.signals.size());
            a.way = way(r);
            a.sections = r.ids<SectionId>(in.sections.size());
            if (a.signal == SignalId::none) r.ok = false;
            h.approaches.push_back(std::move(a));
        });
        rows("tracks", [&](Row& r) {
            Hump::Track t;
            t.number = r.text();
            t.section = r.id<SectionId>(in.sections.size());
            t.way = way(r);
            if (t.section == SectionId::none) r.ok = false;
            h.tracks.push_back(std::move(t));
        });
        rows("brakes", [&](Row& r) {
            Hump::Brake b;
            b.position = static_cast<std::uint8_t>(r.whole());
            b.retarders = r.ids<std::uint32_t>(0xFFFFFFFFu);
            b.section = r.id<SectionId>(in.sections.size());
            b.tracks = r.ids<std::uint16_t>(h.tracks.size());
            b.force = static_cast<std::int32_t>(r.whole());
            b.held = r.whole() != 0;
            if (r.at < r.v.items.size()) b.rest = r.whole() != 0;
            h.brakes.push_back(std::move(b));
        });
        const auto ids = [&](const char* key, auto& out, const std::size_t limit) {
            Value row = canon::array();
            row.items = {cells(key)};
            Row r(row);
            out = r.ids<typename std::decay_t<decltype(out)>::value_type>(limit);
            ok = ok && r.ok;
        };
        ids("tree", h.tree, in.switches.size());
        ids("switches", h.switches, in.switches.size());
        ids("signals", h.signals, in.signals.size());
        ids("sections", h.sections, in.sections.size());
        {
            Row r(cells("air"));
            for (auto* n : {&h.air.starts, &h.air.full, &h.air.closes, &h.air.lift, &h.air.refill}) *n = static_cast<std::int32_t>(r.whole());
            ok = ok && r.ok;
        }
        if (!ok || h.approaches.empty() || h.tracks.empty()) return bad("hump", i);
        humps.push_back(std::move(h));
        ++i;
    }
    in.set_humps(std::move(humps));
    return {};
}

// The group signals.
[[nodiscard]] std::string read_groups(const Value& root, Infrastructure& in) {
    const auto* list = root.find("groups");
    if (!list || !list->is_array()) return {};
    std::vector<GroupSignal> groups;
    for (std::size_t i = 0; i < list->items.size(); ++i) {
        Row row(list->items[i]);
        GroupSignal g;
        g.signal = row.id<SignalId>(in.signals.size());
        const auto* ways = row.next();
        if (!row.ok || g.signal == SignalId::none || !ways || !ways->is_array() || ways->items.empty()) return bad("group signal", i);
        for (const auto& item : ways->items) {
            Row r(item);
            GroupSignal::Way w;
            w.track = r.id<SectionId>(in.sections.size());
            w.dir = r.whole() < 0 ? std::int8_t{-1} : std::int8_t{+1};
            const auto kinds = r.whole();
            w.train = (kinds & 1) != 0;
            w.shunting = (kinds & 2) != 0;
            w.sections = r.ids<SectionId>(in.sections.size());
            const auto* over = r.next();
            if (!over || !over->is_array() || over->items.size() % 2 != 0) return bad("group signal", i);
            for (Row s(*over); s.at < over->items.size();) {
                SwitchSetting set;
                set.sw = s.id<SwitchId>(in.switches.size());
                const auto how = s.whole();
                set.minus = (how & 1) != 0;
                set.flank = (how & 2) != 0;
                if (!s.ok || set.sw == SwitchId::none) return bad("group signal", i);
                w.switches.push_back(set);
            }
            w.path = r.ids<std::uint32_t>(in.edges.size());
            if (!r.ok || w.track == SectionId::none || w.sections.empty() || w.path.empty()) return bad("group signal", i);
            g.ways.push_back(std::move(w));
        }
        groups.push_back(std::move(g));
    }
    in.set_groups(std::move(groups));
    return {};
}

// The author's rules, once the routes are there.
[[nodiscard]] std::string read_author(const Value& root, Infrastructure& in) {
    const auto* author = root.find("author");
    if (!author || !author->is_object()) return {};
    AuthorRules rules;
    const auto rows = [&](const char* key, const auto& read) {
        std::size_t i = 0;
        if (const auto* list = author->find(key); list && list->is_array())
            for (const auto& item : list->items) {
                Row r(item);
                if (!read(r) || !r.ok) return i;
                ++i;
            }
        return static_cast<std::size_t>(-1);
    };
    constexpr auto fine = static_cast<std::size_t>(-1);
    const auto a = rows("routes", [&](Row& r) {
        AuthorRules::OfRoute of;
        of.route = r.id<RouteId>(in.routes.size());
        of.off = r.whole() != 0;
        of.speed_kmh = static_cast<std::int32_t>(std::clamp<std::int64_t>(r.whole(), 0, 1000));
        if (const auto* list = r.next(); list && list->is_array() && list->items.size() % 2 == 0) {
            Row w(*list);
            while (w.ok && w.at < list->items.size()) {
                SwitchSetting set{w.id<SwitchId>(in.switches.size()), w.whole() != 0, true};
                if (set.sw == SwitchId::none) w.ok = false;
                of.add.push_back(set);
            }
            r.ok = r.ok && w.ok;
        } else {
            r.ok = false;
        }
        of.remove = r.ids<SwitchId>(in.switches.size());
        const bool in_order = rules.routes.empty() || rules.routes.back().route < of.route;
        rules.routes.push_back(std::move(of));
        return in_order && rules.routes.back().route != RouteId::none;
    });
    if (a != fine) return bad("route of the author's", a);
    const auto b = rows("tracks", [&](Row& r) {
        AuthorRules::OfTrack of;
        of.section = r.id<SectionId>(in.sections.size());
        of.use = static_cast<std::uint8_t>(r.whole() & 0xFF);
        rules.tracks.push_back(of);
        return of.section != SectionId::none;
    });
    if (b != fine) return bad("track of the author's", b);
    const auto c = rows("bans", [&](Row& r) {
        AuthorRules::Ban ban;
        ban.signal = r.id<SignalId>(in.signals.size());
        ban.route = r.id<RouteId>(in.routes.size());
        ban.text = r.text();
        const auto* list = r.next();
        if (!list || !list->is_array() || list->items.empty() || list->items.size() % 4 != 0) return false;
        Row w(*list);
        while (w.ok && w.at < list->items.size()) {
            using What = AuthorRules::When::What;
            AuthorRules::When when;
            const auto what = w.whole();
            if (what < 0) return false;
            if (what > static_cast<int>(What::direction)) { // a condition of a later program: its words are all that is known of the ban here
                ban.when.clear();
                break;
            }
            when.what = static_cast<What>(what);
            if (when.what == What::occupied) when.section = w.id<SectionId>(in.sections.size());
            else if (when.what == What::position) when.sw = w.id<SwitchId>(in.switches.size());
            else if (when.what == What::route_set) when.route = w.id<RouteId>(in.routes.size());
            else when.stretch = w.id<StretchId>(in.stretches.size());
            const auto first = w.whole(), second = w.whole();
            if (when.what == What::position) when.minus = first != 0;
            if (when.what == What::direction) {
                when.track = static_cast<std::uint8_t>(first);
                when.dir = second < 0 ? std::int8_t{-1} : std::int8_t{+1};
                if (when.stretch == StretchId::none || first < 0 || static_cast<std::size_t>(first) >= in.at(when.stretch).tracks.size()) return false;
            }
            if (when.section == SectionId::none && when.sw == SwitchId::none && when.route == RouteId::none && when.stretch == StretchId::none) return false;
            ban.when.push_back(when);
        }
        r.ok = r.ok && w.ok;
        rules.bans.push_back(std::move(ban));
        return rules.bans.back().signal != SignalId::none;
    });
    if (c != fine) return bad("ban of the author's", c);
    in.set_author(std::move(rules));
    return {};
}

// A route's yes and no, one number in its row.
enum RouteBits : std::uint32_t { track_end = 1, diverging = 2, wrong_track = 4, dead_end = 8, behind_signal = 16, beyond_entry = 32 };

} // namespace

std::string infrastructure_from(const Value& root, std::shared_ptr<Infrastructure>& out) {
    auto infra = std::make_shared<Infrastructure>();
    RouteSearch search;
    if (auto error = read_track(root, *infra, search); !error.empty()) return error;
    if (auto error = find_routes(*infra, search); !error.empty()) return error;
    infra->finish();
    if (auto error = read_author(root, *infra); !error.empty()) return error;
    if (auto error = read_humps(root, *infra); !error.empty()) return error;
    if (auto error = read_groups(root, *infra); !error.empty()) return error;
    out = std::move(infra);
    return {};
}

Value infrastructure_whole_value(const Infrastructure& in) {
    auto root = infrastructure_value(in, {});
    std::erase_if(root.members, [](const auto& member) { return member.first == "search"; });
    // By signal: the sections past it, before it, of its approach; the next signal; is it one onto a depot's tracks.
    Value links = canon::array();
    for (const auto& s : in.signals) {
        Value r = canon::array();
        r.items = {id_value(s.ahead), id_value(s.behind), ids_value(s.approach), id_value(s.next), canon::number(s.inward ? 1 : 0)};
        links.items.push_back(std::move(r));
    }
    canon::put(root, "links", std::move(links));
    Value pairs = canon::array(); // by switch: the other one of its crossover
    for (const auto& w : in.switches) pairs.items.push_back(id_value(w.pair));
    canon::put(root, "pairs", std::move(pairs));
    Value routes = canon::array();
    for (const auto& route : in.routes) {
        Value switches = canon::array(); // three numbers a switch
        for (const auto& w : route.switches)
            for (const double n : {static_cast<double>(ix(w.sw)), w.minus ? 1.0 : 0.0, w.flank ? 1.0 : 0.0}) switches.items.push_back(canon::number(n));
        Value path = canon::array();
        for (const auto e : route.path) path.items.push_back(edge_value(e));
        const std::uint32_t bits = (route.track_end ? track_end : 0u) | (route.diverging ? diverging : 0u) | (route.wrong_track ? wrong_track : 0u) |
                                   (route.dead_end ? dead_end : 0u) | (route.behind_signal ? behind_signal : 0u) | (route.beyond_entry ? beyond_entry : 0u);
        Value r = canon::array();
        r.items = {canon::text(route.key), canon::text(found_name(in, route)), canon::number(static_cast<double>(route.kind)), canon::number(static_cast<double>(route.cls)),
                   id_value(route.station), id_value(route.start), id_value(route.end_signal), id_value(route.next_signal), ids_value(route.sections),
                   std::move(switches), std::move(path), id_value(route.destination), id_value(route.beyond), id_value(route.stretch),
                   canon::number(route.stretch_track), canon::number(route.dir), canon::number(bits)};
        routes.items.push_back(std::move(r));
    }
    canon::put(root, "routes", std::move(routes));
    return root;
}

std::string infrastructure_whole_from(const Value& root, std::shared_ptr<Infrastructure>& out) {
    auto infra = std::make_shared<Infrastructure>();
    auto& in = *infra;
    RouteSearch search;
    if (auto error = read_track(root, in, search); !error.empty()) return error;
    const auto* links = root.find("links");
    const auto* pairs = root.find("pairs");
    const auto* routes = root.find("routes");
    if (count_of(root, "links") != in.signals.size() || count_of(root, "pairs") != in.switches.size() || !routes || !routes->is_array())
        return tr("the line's infrastructure has not its routes");
    for (std::size_t i = 0; i < in.signals.size(); ++i) {
        Row r(links->items[i]);
        auto& s = in.signals[i];
        s.ahead = r.id<SectionId>(in.sections.size());
        s.behind = r.id<SectionId>(in.sections.size());
        s.approach = r.ids<SectionId>(in.sections.size());
        s.next = r.id<SignalId>(in.signals.size());
        s.inward = r.whole() != 0;
        if (!r.ok) return bad("signal's links", i);
    }
    Row pair(*pairs);
    for (std::size_t i = 0; i < in.switches.size(); ++i) in.switches[i].pair = pair.id<SwitchId>(in.switches.size());
    if (!pair.ok) return bad("crossover", 0);
    for (std::size_t i = 0; i < routes->items.size(); ++i) {
        Row r(routes->items[i]);
        Route route;
        route.key = r.text();
        route.name = r.text();
        const auto kind = r.whole(), cls = r.whole();
        route.station = r.id<StationId>(in.stations.size());
        route.start = r.id<SignalId>(in.signals.size());
        route.end_signal = r.id<SignalId>(in.signals.size());
        route.next_signal = r.id<SignalId>(in.signals.size());
        route.sections = r.ids<SectionId>(in.sections.size());
        if (const auto* list = r.next(); list && list->is_array() && list->items.size() % 3 == 0) {
            Row w(*list);
            while (w.ok && w.at < list->items.size()) {
                SwitchSetting set;
                set.sw = w.id<SwitchId>(in.switches.size());
                set.minus = w.whole() != 0;
                set.flank = w.whole() != 0;
                if (set.sw == SwitchId::none) w.ok = false;
                route.switches.push_back(set);
            }
            r.ok = r.ok && w.ok;
        } else {
            r.ok = false;
        }
        route.path = r.ids<std::uint32_t>(in.edges.size());
        route.destination = r.id<SectionId>(in.sections.size());
        route.beyond = r.id<SectionId>(in.sections.size());
        route.stretch = r.id<StretchId>(in.stretches.size());
        route.stretch_track = static_cast<std::uint8_t>(r.whole());
        route.dir = r.whole() < 0 ? std::int8_t{-1} : std::int8_t{+1};
        const auto bits = static_cast<std::uint32_t>(r.whole());
        route.track_end = (bits & track_end) != 0;
        route.diverging = (bits & diverging) != 0;
        route.wrong_track = (bits & wrong_track) != 0;
        route.dead_end = (bits & dead_end) != 0;
        route.behind_signal = (bits & behind_signal) != 0;
        route.beyond_entry = (bits & beyond_entry) != 0;
        if (!r.ok || kind < 0 || kind > 1 || cls < 0 || cls > 2 || route.start == SignalId::none || route.station == StationId::none) return bad("route", i);
        route.kind = static_cast<RouteKind>(kind);
        route.cls = static_cast<RouteClass>(cls);
        if (!route.beyond_entry) in.stations[ix(route.station)].routes.push_back(static_cast<RouteId>(i));
        in.routes.push_back(std::move(route));
    }
    in.finish();
    if (auto error = read_author(root, in); !error.empty()) return error;
    if (auto error = read_humps(root, in); !error.empty()) return error;
    if (auto error = read_groups(root, in); !error.empty()) return error;
    out = std::move(infra);
    return {};
}

} // namespace openrts::signalling
