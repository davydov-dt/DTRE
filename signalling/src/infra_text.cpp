// The infrastructure as a text's value (include/openrts/signalling/canonical.hpp): what a real
// route's console is sent instead of the files it would build the graph from. Rows of numbers,
// -1 for «none»: the nodes, edges, sections, switches, signals, stations and stretches; the
// routes and the links found with them are found again where it is read (find_routes), by the
// search's limits sent along, and the hash says whether both ends found the same.

#include <openrts/signalling/canonical.hpp>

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
            if (t.one_way) track.items.push_back(canon::number(1));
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
    return root;
}

std::string infrastructure_from(const Value& root, std::shared_ptr<Infrastructure>& out) {
    if (!root.is_object()) return tr("the line's infrastructure is not an object");
    const auto bad = [](const char* what, const std::size_t row) { return trf("the line's infrastructure: %s %zu does not read", what, row); };
    const std::size_t n_nodes = count_of(root, "nodes"), n_edges = count_of(root, "edges"), n_sections = count_of(root, "sections"),
                      n_switches = count_of(root, "switches"), n_signals = count_of(root, "signals"), n_stations = count_of(root, "stations"),
                      n_stretches = count_of(root, "stretches");
    if (n_nodes == 0 || n_edges == 0 || n_stations == 0) return tr("the line's infrastructure has no track");
    auto infra = std::make_shared<Infrastructure>();
    auto& in = *infra;
    RouteSearch search;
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
                    track.one_way = tr_row.ok && tr_row.at < t.items.size() && t.items[tr_row.at].is_number() && t.items[tr_row.at].number != 0;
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
    if (auto error = find_routes(in, search); !error.empty()) return error;
    in.finish();
    out = std::move(infra);
    return {};
}

} // namespace openrts::signalling
