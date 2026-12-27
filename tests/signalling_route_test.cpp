// The interlocking's infrastructure of a real route
// (signalling/route_infrastructure.hpp, stage 1 of
// docs/native-signalling-implementation.md): a station and a stretch written
// by hand as the derivation gives them, built into the graph the World runs
// on: the sections and their kinds, the switches, the signals, the stretch
// and its blocks, the routes found by the same search as on a drawn line
// (rules 5 among them), the variants and their limit, a wye's twist, the
// place of a train among the edges; then a route set on it, a train run
// through it by its extents and the route released.
//
// With a game folder (argv[1]): Kuban built whole (every station with its
// routes, within bounds of time and size), receptions set on it.
//
//   openrts_signalling_route_test --report <game> [route] [--slack N] [--variants N] [station…]
//       the numbers of a route: per station, the variants, the times, the
//       snapshot's size; with a station, its sections, signals and routes.

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/chain.hpp>
#include <openrts/signalling/route_infrastructure.hpp>
#include <openrts/signalling/occupancy.hpp>
#include <openrts/signalling/route_line.hpp>
#include <openrts/signalling/route_profile.hpp>
#include <openrts/signalling/sim/line.hpp>
#include <openrts/signalling/sim/simulator.hpp>
#include <openrts/signalling/sim/timetable_line.hpp>
#include <openrts/signalling/variants.hpp>
#include <openrts/signalling/way.hpp>
#include <openrts/signalling/world.hpp>
#include <openrts/simulation/electrification.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace openrts;
namespace sg = openrts::signalling;
using sg::ix;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

double since(const std::chrono::steady_clock::time_point from) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
}

// A route's track written by hand: nodes at metres, straight pieces.
struct Maker {
    sg::RouteTrack t;
    sg::RouteStations rs;
    std::uint32_t next_tdb = 1;

    std::uint32_t node(const bool junction, const double x, const double z) {
        sg::RouteTrack::Node n;
        n.tdb = next_tdb++;
        n.junction = junction;
        n.x = x;
        n.z = z;
        n.count = junction ? 3 : 1;
        t.nodes.push_back(n);
        return static_cast<std::uint32_t>(t.nodes.size() - 1);
    }
    std::uint32_t sw(const double x, const double z = 0.0) { return node(true, x, z); }
    std::uint32_t end(const double x, const double z = 0.0) { return node(false, x, z); }

    // A piece from a (by its way there: 0 the stem, 1 the plus, 2 the minus; an end's: 0) to b.
    std::uint32_t piece(const std::uint32_t a, const int pa, const std::uint32_t b, const int pb, const double length = 0.0) {
        sg::RouteTrack::Piece p;
        p.tdb = next_tdb++;
        p.a = a;
        p.b = b;
        p.length = length > 0.0 ? length : std::hypot(t.nodes[b].x - t.nodes[a].x, t.nodes[b].z - t.nodes[a].z);
        p.line = {{t.nodes[a].x, t.nodes[a].z}, {t.nodes[b].x, t.nodes[b].z}};
        p.offsets = {0.0, p.length};
        t.pieces.push_back(p);
        const auto id = static_cast<std::uint32_t>(t.pieces.size() - 1);
        t.nodes[a].pieces[pa] = id;
        t.nodes[b].pieces[pb] = id;
        return id;
    }

    void signal(const std::uint32_t piece, const double offset, const int dir, const std::string& name, const sg::SignalFunction function,
                const bool wrong_track = false) {
        sg::RouteTrack::Signal s;
        s.piece = piece;
        s.offset = offset;
        s.dir = dir;
        s.name = name;
        s.function = function;
        s.wrong_track = wrong_track;
        s.lenses = function == sg::SignalFunction::shunt ? "БС" : "ЖЗК";
        s.items = {next_tdb++};
        t.signals.push_back(s);
    }

    std::size_t station(const std::string& name) {
        sg::DerivedStation s;
        s.name = name;
        s.key = name;
        rs.stations.push_back(s);
        return rs.stations.size() - 1;
    }
    void area(const std::size_t station, const std::uint32_t piece, const double from, const double to) {
        rs.stations[station].area.push_back({piece, from, to});
    }
    void whole(const std::size_t station, const std::uint32_t piece) { area(station, piece, 0.0, t.pieces[piece].length); }
    void track(const std::size_t station, const std::string& number, const std::uint32_t piece, const double from, const double to) {
        sg::StationTrack tr;
        tr.number = number;
        tr.spans.push_back({piece, from, to});
        rs.stations[station].tracks.push_back(tr);
    }
};

const sg::Section* section(const sg::Infrastructure& in, const std::string& key) {
    const auto id = in.section(key);
    return id == sg::SectionId::none ? nullptr : &in.at(id);
}

bool has_route(const sg::Infrastructure& in, const std::string& key) { return in.route(key) != sg::RouteId::none; }

std::string routes_of(const sg::Infrastructure& in, const sg::StationId station) {
    std::string text;
    for (const auto id : in.at(station).routes) text += " [" + in.at(id).key + "]";
    return text;
}

// A double-track line, x growing the odd way; station «А» from 2000 to 4000 with two main
// tracks, a side track and a crossover in each throat, then the stretch on to «Б»:
//
//   II  ─НД─<s2>─────────────[IIП]────────────<s4>─Ч──
//             \                               /
//   I   ─Н──<s1>─<s3>────────[IП]──────<s5>─<s6>─ЧД──
//                   \────────[3П]──────/
//
// `shunt_at_edge`: a shunting signal М1 between the entry signal Н and the throat, facing in.
struct Line {
    Maker m;
    std::size_t a = 0, b = 0;
    // The pieces of an odd train's way from the stretch onto track 3.
    std::uint32_t p_in = 0, p_13 = 0, p_i = 0, p_3 = 0;
    std::uint32_t p_56 = 0, p_out = 0; // and on from track 3 onto the stretch's track I
    std::uint32_t p_ii = 0;            // track II
};

Line double_track(const bool shunt_at_edge, const bool second_station = true) {
    Line l;
    auto& m = l.m;
    l.a = m.station("А");
    const double east = second_station ? 9000 : 6000;
    // Track I (z = 0).
    const auto w0 = m.end(0, 0);
    const auto s1 = m.sw(2300, 0); // its stem east, the crossover from II on its minus
    const auto s3 = m.sw(2500, 0); // its stem west, track 3 on its minus
    const auto s5 = m.sw(3500, 0); // its stem east, track 3 on its minus
    const auto s6 = m.sw(3700, 0); // its stem west, the crossover to II on its minus
    const auto e0 = m.end(east, 0);
    // Track II (z = 5).
    const auto w2 = m.end(0, 5);
    const auto s2 = m.sw(2200, 5); // its stem west, the crossover to I on its minus
    const auto s4 = m.sw(3800, 5); // its stem east, the crossover from I on its minus
    const auto e2 = m.end(east, 5);
    const auto p_in1 = m.piece(w0, 0, s1, 1);
    const auto p_13 = m.piece(s1, 0, s3, 0);
    const auto p_i = m.piece(s3, 1, s5, 1);
    const auto p_3 = m.piece(s3, 2, s5, 2, 1010);
    const auto p_56 = m.piece(s5, 0, s6, 0);
    const auto p_out1 = m.piece(s6, 1, e0, 0);
    const auto p_in2 = m.piece(w2, 0, s2, 0);
    const auto p_ii = m.piece(s2, 1, s4, 1);
    const auto p_x1 = m.piece(s2, 2, s1, 2, 100);
    const auto p_x2 = m.piece(s6, 2, s4, 2, 100);
    const auto p_out2 = m.piece(s4, 0, e2, 0);
    l.p_in = p_in1;
    l.p_13 = p_13;
    l.p_i = p_i;
    l.p_3 = p_3;
    l.p_56 = p_56;
    l.p_out = p_out1;
    l.p_ii = p_ii;
    using F = sg::SignalFunction;
    // The entry signals at x = 2000 and x = 4000, a block signal on each track of each stretch.
    m.signal(p_in1, 2000, +1, "Н", F::entry);
    m.signal(p_in2, 2000, +1, "НД", F::entry, true);
    m.signal(p_out1, 300, -1, "ЧД", F::entry, true);
    m.signal(p_out2, 200, -1, "Ч", F::entry);
    m.signal(p_in1, 1000, +1, "1", F::block);
    m.signal(p_in2, 1000, -1, "2", F::block);
    m.signal(p_out1, 1300, +1, "3", F::block);
    m.signal(p_out2, 1200, -1, "4", F::block);
    // The exit signals at the tracks' ends.
    m.signal(p_i, 900, +1, "НI", F::exit);
    m.signal(p_i, 100, -1, "ЧI", F::exit);
    m.signal(p_3, 900, +1, "Н3", F::exit);
    m.signal(p_3, 100, -1, "Ч3", F::exit);
    m.signal(p_ii, 1500, +1, "НII", F::exit);
    m.signal(p_ii, 100, -1, "ЧII", F::exit);
    if (shunt_at_edge) m.signal(p_in1, 2100, +1, "М1", F::shunt);
    // The station's area: from the entry signals inward.
    m.area(l.a, p_in1, 2000, 2300);
    m.area(l.a, p_in2, 2000, 2200);
    for (const auto p : {p_13, p_i, p_3, p_56, p_ii, p_x1, p_x2}) m.whole(l.a, p);
    m.area(l.a, p_out1, 0, 300);
    m.area(l.a, p_out2, 0, 200);
    m.track(l.a, "I", p_i, 100, 900);
    m.track(l.a, "II", p_ii, 100, 1500);
    m.track(l.a, "3", p_3, 100, 900);
    if (second_station) {
        // «Б»: its two main tracks from x = 7000 on, no switch.
        l.b = m.station("Б");
        m.signal(p_out1, 3300, +1, "Н", F::entry);
        m.signal(p_out2, 3200, +1, "НД", F::entry, true);
        m.signal(p_out1, 5000, +1, "НI", F::exit);
        m.signal(p_out2, 4900, -1, "ЧII", F::exit);
        m.area(l.b, p_out1, 3300, 5300);
        m.area(l.b, p_out2, 3200, 5200);
        m.track(l.b, "I", p_out1, 3400, 5000);
        m.track(l.b, "II", p_out2, 3300, 4900);
    }
    return l;
}

void test_station() {
    auto l = double_track(false);
    const auto built = sg::build_route(l.m.t, l.m.rs);
    check(built.ok(), "the hand-made line builds: " + built.error);
    if (!built.ok()) return;
    const auto& in = *built.infra;
    const auto& r = built.report;
    check(in.stations.size() == 2 && in.stations[0].name == "А" && in.stations[1].name == "Б", "two stations, the even end's first");
    check(in.switches.size() == 6, "six switches (" + std::to_string(in.switches.size()) + ")");
    check(r.twists == 0 && r.slot_errors == 0 && r.bad_junctions == 0, "no twist, no bad junction on a plain station");
    check(r.orientation_classes == 1, "one class of directions (" + std::to_string(r.orientation_classes) + ")");
    const auto a = in.station("А");
    // The sections and their kinds.
    for (const auto* key : {"А:IП", "А:IIП", "А:3П", "А:НП", "А:НДП", "А:ЧП", "А:ЧДП"}) {
        const auto* s = section(in, key);
        check(s && s->kind == sg::SectionKind::track, std::string("section ") + key + " is a track");
    }
    check(section(in, "А:IП") && section(in, "А:IП")->track == "I", "IП is track I's section");
    check(in.at(a).tracks.size() == 3, "the station's three tracks have their sections");
    std::size_t switch_sections = 0;
    for (const auto id : in.at(a).sections)
        if (in.at(id).kind == sg::SectionKind::switch_area) ++switch_sections;
    check(switch_sections == 6, "a section a switch (" + std::to_string(switch_sections) + ")");
    for (const auto& w : in.switches) {
        check(w.stem != sg::no_edge && w.plus != sg::no_edge && w.minus != sg::no_edge, "switch " + w.number + " has its three ways");
        for (const auto e : {w.stem, w.plus, w.minus}) check(in.edges[e].section == w.section, "switch " + w.number + ": its ways begin in its own section");
        check(in.at(w.section).name == w.number + "СП", "switch " + w.number + " lies in " + w.number + "СП");
    }
    // The numbers by the CIS rule: odd from the even end.
    {
        std::set<std::string> numbers;
        for (const auto& w : in.switches) numbers.insert(w.number);
        check(numbers == std::set<std::string>{"1", "3", "5", "2", "4", "6"}, "the switches are numbered 1, 3, 5 and 2, 4, 6");
    }
    std::size_t paired = 0;
    for (const auto& w : in.switches)
        if (w.pair != sg::SwitchId::none) ++paired;
    check(paired == 4, "two crossovers: four switches in pairs (" + std::to_string(paired) + ")");
    // The signals.
    const auto n = in.signal("А:Н");
    check(n != sg::SignalId::none && in.at(n).kind == sg::SignalKind::entry && in.at(n).dir == +1, "Н is an entry signal for odd trains");
    const auto ch = in.signal("А:Ч");
    check(ch != sg::SignalId::none && in.at(ch).dir == -1, "Ч serves even trains");
    check(in.signal("А:НД") != sg::SignalId::none && in.at(in.signal("А:НД")).wrong_track, "НД is the entry from the wrong track");
    check(in.signal("Б:Н") != sg::SignalId::none && in.signal("Б:Н") != n, "station Б has its own Н");
    if (n != sg::SignalId::none) {
        check(in.at(n).ahead == in.section("А:НП"), "past Н lies НП");
        check(!in.at(n).approach.empty() && in.at(in.at(n).approach.front()).kind == sg::SectionKind::block, "before Н lies a block of the stretch");
    }
    // The stretches: the line's end — А and А — Б; two tracks each, I odd and II even.
    check(in.stretches.size() == 2, "two stretches (" + std::to_string(in.stretches.size()) + ")");
    const auto ab = in.stretch("А — Б");
    check(ab != sg::StretchId::none, "the stretch А — Б");
    if (ab != sg::StretchId::none) {
        const auto& st = in.at(ab);
        check(st.tracks.size() == 2, "А — Б has two tracks");
        if (st.tracks.size() == 2) {
            check(st.tracks[0].name == "I" && st.tracks[0].normal_dir == +1, "its track I runs the odd way");
            check(st.tracks[1].name == "II" && st.tracks[1].normal_dir == -1, "its track II runs the even way");
            check(st.tracks[0].sections.size() == 2 && st.tracks[1].sections.size() == 2, "each cut in two blocks at its signal");
            check(st.tracks[0].signals.size() == 2, "a border each way between two blocks");
            for (const auto& tr : st.tracks)
                for (const auto id : tr.sections) check(in.at(id).kind == sg::SectionKind::block, "a stretch's section is a block");
        }
        check(in.at(a).right == ab && in.at(in.station("Б")).left == ab, "it is А's right and Б's left");
    }
    check(r.signals_made == 4, "a border made for the other way at each of the four block signals (" + std::to_string(r.signals_made) + ")");
    // The blocks next to a station under the names its diagram draws them by, the other station's too.
    check(section(in, "А:ЧД-1") != nullptr, "the first block past ЧД is «ЧД-1» of А");
    check(section(in, "Б:Н-1") != nullptr, "the first block before Б's Н is «Н-1» of Б");
    check(section(in, "Б:Н-2") == section(in, "А:ЧД-1") && section(in, "Б:Н-2") != nullptr, "a block both diagrams draw answers to both names");
    // The routes.
    const auto text = routes_of(in, a);
    for (const auto* key : {"А:Н-IП", "А:Н-3П", "А:НД-IIП", "А:НД-IП", "А:НД-3П", "А:Ч-IIП", "А:Ч-IП", "А:Ч-3П", "А:ЧД-IП", "А:ЧД-3П", "А:НI-Б",
                            "А:Н3-Б", "А:НII-Б", "А:ЧI-перегон", "А:ЧII-перегон"})
        check(has_route(in, key), std::string("route ") + key + " is found among:" + text);
    check(has_route(in, "А:НI-Б по II"), "from НI by the wrong track of the stretch:" + text);
    if (const auto id = in.route("А:НI-Б по II"); id != sg::RouteId::none) check(in.at(id).wrong_track && in.at(id).diverging, "it is by the wrong track, over a minus");
    if (const auto id = in.route("А:Н-3П"); id != sg::RouteId::none) {
        const auto& route = in.at(id);
        check(route.cls == sg::RouteClass::reception && route.diverging && route.track_end, "Н → 3П is a reception over a minus");
        check(route.end_signal == in.signal("А:Ч3") && route.next_signal == in.signal("А:Н3"), "it ends at Ч3 as clicked, Н3 the next signal");
        check(route.sections.size() == 4 && route.sections.front() == in.section("А:НП") && route.sections.back() == in.section("А:3П"),
              "it locks НП, two switch sections and 3П (" + std::to_string(route.sections.size()) + ")");
    }
    // Rules 5: no shunting signal at the throat's edge, no shunting route toward the stretch.
    std::size_t shunting = 0;
    for (const auto id : in.at(a).routes) {
        const auto& route = in.at(id);
        if (route.kind != sg::RouteKind::shunting) continue;
        ++shunting;
        check(!route.behind_signal, "no shunting route behind a signal where none stands: " + route.key);
        for (const auto* key : {"А:НП", "А:НДП", "А:ЧП", "А:ЧДП"}) check(route.destination != in.section(key), "no shunting route toward the stretch: " + route.key);
    }
    check(shunting == 0, "every shunting move here would run out toward a stretch: none is found (" + std::to_string(shunting) + ")");
    // A train's place among the edges.
    const auto piece_i = l.m.t.pieces[l.p_i].tdb;
    const auto e = built.binding.edge_at(piece_i, 500.0);
    check(e != sg::no_edge && in.edges[e].section == in.section("А:IП"), "500 m along track I's piece is in IП");
    const auto near = built.binding.edge_at(piece_i, 5.0);
    check(near != sg::no_edge && in.at(in.edges[near].section).kind == sg::SectionKind::switch_area, "5 m from the switch is in its section");
    check(built.binding.edge_at(999999, 0.0) == sg::no_edge, "no edge for a piece the route has not");
    check(built.binding.switch_junction.size() == in.switches.size() && built.binding.signal_items.size() == in.signals.size(),
          "every switch has its junction, every signal its items");
    {
        std::int64_t mm = 0;
        for (const auto& span : built.binding.pieces.at(piece_i)) mm += in.edges[span.edge].length_mm;
        check(mm == 1000000, "the edges of a piece add up to its length (" + std::to_string(mm) + " mm)");
    }
}

// A park of a station joining a stretch's main track out on the line (testers 2026-12-21, Kuban's
// Краснодар-1 — Краснодар-2: Краснодар-2's yard of tracks 31–35 on main track I took the track as
// its area, the stretch kept only track II). The stations derived from labels, the line built:
//
//   II  ─НД──────[А II]──────Ч────────────────2────────────────НД──────[Б II]──────Ч──
//   I   ─Н──<a1>─[А I]─<a2>──ЧД─────────<j>─────────1──────────Н──<b1>─[Б I]─<b2>──ЧД──
//            \──[А 3]──/                /                          \──[Б 3]──/
//                          [Б 31]──<p>─/
//                          [Б 32]──/
void test_park_on_stretch() {
    Maker m;
    using F = sg::SignalFunction;
    // Track I.
    const auto w1 = m.end(0, 0);
    const auto a1 = m.sw(1200, 0); // its stem west, track 3 on its minus
    const auto a2 = m.sw(1800, 0); // its stem east
    const auto j = m.sw(5000, 0);  // the park's junction: its stem east, the line west on its plus, the park on its minus
    const auto b1 = m.sw(9200, 0);
    const auto b2 = m.sw(9800, 0);
    const auto e1 = m.end(11000, 0);
    const auto p_w1 = m.piece(w1, 0, a1, 0);
    const auto p_ai = m.piece(a1, 1, a2, 1);
    const auto p_a3 = m.piece(a1, 2, a2, 2, 610);
    const auto p_line_w = m.piece(a2, 0, j, 1);
    const auto p_line_e = m.piece(j, 0, b1, 0);
    const auto p_bi = m.piece(b1, 1, b2, 1);
    const auto p_b3 = m.piece(b1, 2, b2, 2, 610);
    const auto p_e1 = m.piece(b2, 0, e1, 0);
    // The park: its switch 300 m off the junction, its two tracks.
    const auto p = m.sw(4700, -40); // its stem toward the junction
    const auto end31 = m.end(4400, -40);
    const auto end32 = m.end(4400, -46);
    const auto p_conn = m.piece(j, 2, p, 0);
    const auto p_31 = m.piece(p, 1, end31, 0);
    const auto p_32 = m.piece(p, 2, end32, 0);
    // Track II, no switch.
    const auto w2 = m.end(0, 5);
    const auto e2 = m.end(11000, 5);
    const auto p_ii = m.piece(w2, 0, e2, 0);
    // The entry signals; a block signal on each track of the stretch, track I's between the junction and Б.
    m.signal(p_w1, 900, +1, "Н", F::entry);
    m.signal(p_line_w, 300, -1, "ЧД", F::entry, true);
    m.signal(p_line_e, 2000, +1, "1", F::block);
    m.signal(p_line_e, 3900, +1, "Н", F::entry);
    m.signal(p_line_e, 7, -1, "МС", F::shunt); // the junction's shunting signal, 7 m before it
    m.signal(p_e1, 300, -1, "ЧД", F::entry, true);
    m.signal(p_ii, 900, +1, "НД", F::entry, true);
    m.signal(p_ii, 2100, -1, "Ч", F::entry);
    m.signal(p_ii, 5500, -1, "2", F::block);
    m.signal(p_ii, 8900, +1, "НД", F::entry, true);
    m.signal(p_ii, 10100, -1, "Ч", F::entry);
    m.signal(p_ai, 550, +1, "НI", F::exit);
    m.signal(p_ai, 50, -1, "ЧI", F::exit);
    m.signal(p_bi, 550, +1, "НI", F::exit);
    m.signal(p_bi, 50, -1, "ЧI", F::exit);
    // The labels the stations are derived from.
    const auto label = [&](const std::string& text, const std::uint32_t piece, const double from, const double to) {
        sg::RouteTrack::Mark mark;
        mark.kind = sg::RouteTrack::Mark::Kind::siding;
        mark.text = text;
        mark.spans = {{piece, from, to}};
        m.t.marks.push_back(mark);
    };
    label("А п.I", p_ai, 50, 550);
    label("А п.3", p_a3, 50, 560);
    label("А п.II", p_ii, 1000, 2000);
    label("Б п.I", p_bi, 50, 550);
    label("Б п.3", p_b3, 50, 560);
    label("Б п.II", p_ii, 9000, 10000);
    label("Б п.31", p_31, 0, m.t.pieces[p_31].length);
    label("Б п.32", p_32, 0, m.t.pieces[p_32].length);
    const simulation::TrackNetwork network(formats::TrackDatabase{}, formats::TrackSectionLibrary{});
    const formats::RouteDatabase database;
    const auto rs = sg::derive_stations(m.t, network, database);
    const auto* b = rs.find("Б");
    check(rs.find("А") != nullptr && b != nullptr, "the park on the stretch: stations А and Б derived");
    if (!b) return;
    // Б's area: its park and its switch at the junction, the main track from Б's Н on; not the line.
    bool park = false, line = false;
    for (const auto& a : b->area) {
        park = park || a.piece == p_conn || a.piece == p_31;
        if (a.piece == p_line_w || (a.piece == p_line_e && a.from < 3899.0)) line = true;
    }
    check(park, "the park on the stretch: Б's area has its park");
    check(!line, "the park on the stretch: Б's area takes no main track past its Н, from the junction neither way");
    check(b->line_junctions == std::vector<std::uint32_t>{j}, "the park on the stretch: its junction is Б's one out on the line");
    const auto* a_st = rs.find("А");
    check(a_st != nullptr && a_st->line_junctions.empty(), "the park on the stretch: А has none");
    const auto built = sg::build_route(m.t, rs);
    check(built.ok(), "the park on the stretch: the line builds: " + built.error);
    if (!built.ok()) return;
    const auto& in = *built.infra;
    const auto sb = in.station("Б");
    check(sb != sg::StationId::none, "the park on the stretch: Б built");
    if (sb == sg::StationId::none) return;
    check(in.at(sb).switches.size() == 4, "the park on the stretch: Б keeps its two switches, its park's and the junction's (" +
                                              std::to_string(in.at(sb).switches.size()) + ")");
    bool has_31 = false;
    for (const auto& tr : in.at(sb).tracks) has_31 = has_31 || tr.number == "31";
    check(has_31, "the park on the stretch: track 31 is Б's");
    // The junction's shunting signal stays the park's: the few metres to the switch are its section.
    const auto ms = in.signal("Б:МС");
    check(ms != sg::SignalId::none && in.at(ms).station == sb, "the park on the stretch: МС at the junction is Б's");
    if (ms != sg::SignalId::none) {
        bool into_park = false;
        for (const auto id : in.at(sb).routes) into_park = into_park || (in.at(id).start == ms && in.at(id).destination == in.section("Б:31П"));
        check(into_park, "the park on the stretch: a shunting route from МС into track 31:" + routes_of(in, sb));
    }
    check(built.report.chains_joined == 1, "the park on the stretch: track I's blocks joined through the junction (" +
                                               std::to_string(built.report.chains_joined) + ")");
    const auto ab = in.stretch("А — Б");
    check(ab != sg::StretchId::none, "the park on the stretch: the stretch А — Б");
    if (ab == sg::StretchId::none) return;
    const auto& st = in.at(ab);
    check(st.tracks.size() == 2, "the park on the stretch: А — Б has both tracks (" + std::to_string(st.tracks.size()) + ")");
    if (st.tracks.size() != 2) return;
    check(st.tracks[0].name == "I" && st.tracks[0].normal_dir == +1, "the park on the stretch: track I runs the odd way");
    check(st.tracks[1].name == "II" && st.tracks[1].normal_dir == -1 && st.tracks[1].sections.size() == 2,
          "the park on the stretch: track II, the even way, two blocks");
    // Track I: a block from А's ЧД to the junction, two on from it past the block signal 1 to Б's Н.
    check(st.tracks[0].sections.size() == 3, "the park on the stretch: track I's three blocks (" + std::to_string(st.tracks[0].sections.size()) + ")");
    for (const auto& tr : st.tracks)
        for (const auto id : tr.sections) check(in.at(id).kind == sg::SectionKind::block, "the park on the stretch: a stretch's section is a block");
    check(in.at(in.station("А")).right == ab && in.at(sb).left == ab, "the park on the stretch: it is А's right and Б's left");
}

// One station under two spellings (docs "One station under two names": the platforms' «Водный»,
// the route database's «рзд. Водный» on Novokuznetsk; «Каспийск - Курорт» and «Каспийск-Курорт» on
// Chernyshevsk were two consoles each). Two places of the name, each with its own entries:
//
//   ─Н──<a1>─[Водный I = рзд. Водный 1]─<a2>──Ч─────1────2─────Н──<b1>─[ст. Водный I]─<b2>──Ч──
//        \──────[рзд. Водный 3]────────/                            \──[ст. Водный 3]──/
void test_two_spellings() {
    const auto core = [](const char* a, const char* b, const bool same) {
        check((sg::station_name_core(a) == sg::station_name_core(b)) == same,
              std::string("the names «") + a + "» and «" + b + "»: " + (same ? "one" : "two") + " («" + sg::station_name_core(a) + "», «" +
                  sg::station_name_core(b) + "»)");
    };
    core("Каспийск - Курорт", "Каспийск-Курорт", true);
    core("Каспийск – Курорт", "КАСПИЙСК -Курорт", true);
    core("Водный", "рзд. Водный", true);
    core("Водный", "рзд.Водный", true);
    core("Водный", "Разъезд Водный", true);
    core("ст.Стрий", "Станція Стрий", true);
    core("о.п. Лесная", "ст. Лесная", true);
    core("Рзд. 1412Км", "Рзд. 1412 км", true);
    core("Б/п 1466км", "Б/п 1466 км", true);
    core("\x43ибирь", "Сибирь", true); // a Latin C
    core("\x43\x41\x42", "САВ", false); // a word all in Latin
    // Other places: a number, a hyphen or a space in the name, a word that only begins as a kind.
    core("Успенская", "Успенская-II", false);
    core("Успенская II", "Успенская-II", false);
    core("Краснодар-1", "Краснодар-2", false);
    core("Нижневолжск", "Нижневолжск ЭЧ", false);
    core("Степная", "епная", false);
    core("Опорная", "орная", false);
    core("Рзд. 17 км", "Рзд. 35 км", false);
    core("Б/п 1466 км", "1466 км", false);
    check(!sg::station_name_core("Станция").empty(), "a kind alone is a name");

    Maker m;
    using F = sg::SignalFunction;
    const auto w = m.end(0, 0);
    const auto a1 = m.sw(1200, 0);
    const auto a2 = m.sw(1800, 0);
    const auto b1 = m.sw(9200, 0);
    const auto b2 = m.sw(9800, 0);
    const auto e = m.end(11000, 0);
    const auto p_w = m.piece(w, 0, a1, 0);
    const auto p_ai = m.piece(a1, 1, a2, 1);
    const auto p_a3 = m.piece(a1, 2, a2, 2, 610);
    const auto p_line = m.piece(a2, 0, b1, 0);
    const auto p_bi = m.piece(b1, 1, b2, 1);
    const auto p_b3 = m.piece(b1, 2, b2, 2, 610);
    const auto p_e = m.piece(b2, 0, e, 0);
    m.signal(p_w, 900, +1, "Н", F::entry);
    m.signal(p_line, 300, -1, "Ч", F::entry);
    m.signal(p_line, 7100, +1, "Н", F::entry);
    m.signal(p_e, 300, -1, "Ч", F::entry);
    const auto mark = [&](const bool platform, const std::string& station, const std::string& text, const std::uint32_t piece, const double from,
                          const double to) {
        sg::RouteTrack::Mark made;
        made.kind = platform ? sg::RouteTrack::Mark::Kind::platform : sg::RouteTrack::Mark::Kind::siding;
        made.station = station;
        made.text = text;
        made.spans = {{piece, from, to}};
        m.t.marks.push_back(made);
    };
    mark(true, "Водный", "Водный п.I", p_ai, 100, 500);
    mark(true, "ст. Водный", "ст. Водный п.I", p_bi, 100, 500);
    mark(true, "рзд.Водный", "рзд.Водный п.3", p_a3, 50, 560);
    mark(false, "", "рзд.Водный п.1", p_ai, 50, 550);
    mark(false, "", "разъезд Водный п.5", p_w, 1000, 1100); // of the label alone: no «разъезд» park
    mark(false, "", "ст. Водный п.3", p_b3, 50, 560);
    const simulation::TrackNetwork network(formats::TrackDatabase{}, formats::TrackSectionLibrary{});
    const formats::RouteDatabase database;
    const auto rs = sg::derive_stations(m.t, network, database);
    std::string names;
    for (const auto& s : rs.stations) names += " «" + s.name + "»";
    check(rs.stations.size() == 2, "two spellings: the place under two is one station, the other place of the name stays:" + names);
    const auto* here = rs.find("Водный");
    const auto* there = rs.find("ст. Водный");
    check(here != nullptr && here == rs.find("рзд.Водный"), "two spellings: either finds the station");
    check(here != nullptr && there != nullptr && here != there, "two spellings: the same name past the entry signals is another station");
    if (!here || !there || here == there) return;
    check(here->name == "Водный", "two spellings: the platforms' name shown («" + here->name + "»)");
    std::string numbers;
    std::size_t platforms = 0;
    for (const auto& tr : here->tracks) {
        numbers += " " + tr.number;
        platforms += tr.platform ? 1 : 0;
    }
    check(here->tracks.size() == 3 && platforms == 2, "two spellings: its tracks I (and 1, the same rails), 3 and 5:" + numbers);
    check(here->parks.empty(), "two spellings: the place's kind is no park of it");
    std::size_t open = 0;
    for (const auto* s : {here, there})
        for (const auto& c : s->cuts) open += c.signal < 0 ? 1 : 0;
    check(here->cuts.size() == 2 && there->cuts.size() == 2 && open == 0, "two spellings: each area ends at its two entries");
    bool said = false;
    for (const auto& n : rs.notes) said = said || n.find("рзд.Водный") != std::string::npos;
    check(said, "two spellings: a note says so");

    // The platforms' halt on a station's main track (Malohitovka_V's «ОП. НОВОРОДНИКОВЫЙ»), the
    // station named by its labels only: one station, by its own name.
    m.t.marks.clear();
    mark(true, "ОП. ЛЕСНАЯ", "ОП. ЛЕСНАЯ п.I", p_ai, 100, 500);
    mark(false, "", "Лесная п.3", p_a3, 50, 560);
    mark(true, "Водный", "Водный п.I", p_bi, 100, 500);
    const auto halted = sg::derive_stations(m.t, network, database);
    const auto* station = halted.find("Лесная");
    check(halted.stations.size() == 2 && station != nullptr && station == halted.find("ОП. ЛЕСНАЯ"), "a station and its halt: one");
    check(station && station->name == "Лесная" && station->key == sg::station_key("Лесная"),
          "a station and its halt: the station's name («" + (station ? station->name : std::string()) + "»)");
    check(station && station->tracks.size() == 2, "a station and its halt: the tracks of both");
    said = false;
    for (const auto& n : halted.notes) said = said || (n.find("«Лесная»") != std::string::npos && n.find("«ОП. ЛЕСНАЯ»") != std::string::npos);
    check(said, "a station and its halt: the note names both");
}

void test_rules5() {
    auto l = double_track(true);
    const auto built = sg::build_route(l.m.t, l.m.rs);
    check(built.ok(), "the line with М1 builds: " + built.error);
    if (!built.ok()) return;
    const auto& in = *built.infra;
    const auto a = in.station("А");
    const auto m1 = in.signal("А:М1");
    check(m1 != sg::SignalId::none && in.at(m1).kind == sg::SignalKind::shunt, "М1 is a shunting signal of А");
    const auto text = routes_of(in, a);
    // An even shunting move from track I toward the stretch ends behind М1, which brings it back.
    check(has_route(in, "А:ЧI-за М1 м"), "ЧI → за М1 is found among:" + text);
    if (const auto id = in.route("А:ЧI-за М1 м"); id != sg::RouteId::none) {
        const auto& route = in.at(id);
        check(route.behind_signal && route.end_signal == m1, "it ends behind М1");
        check(route.destination == in.section("А:НП"), "its end is the section before the entry signal");
        for (const auto s : route.sections) check(in.at(s).kind == sg::SectionKind::switch_area, "it locks the throat only");
        check(in.find_route(route.start, m1, sg::SectionId::none, sg::RouteKind::shunting) == &route, "it is picked by its signal");
        check(in.find_route(route.start, sg::SignalId::none, in.section("А:НП"), sg::RouteKind::shunting) == nullptr, "and never by the section");
    }
    check(has_route(in, "А:М1-IП м"), "М1 → IП is found among:" + text);
    // The other throat has no such signal: still no route toward the stretch there.
    for (const auto id : in.at(a).routes) {
        const auto& route = in.at(id);
        if (route.kind == sg::RouteKind::shunting && route.behind_signal) check(route.end_signal == m1, "only М1 ends a move toward a stretch: " + route.key);
    }
}

// The variant buttons of a line (signalling/variants.hpp), whatever its stations: every way that is not
// the main one is told from each better one by a button; its own buttons and its ends give it back; no
// button is there for nothing; the numbers go from В1 with no gap; a second count gives the same.
void variant_buttons(const sg::Infrastructure& in, const std::string& what) {
    std::size_t ways = 0, untold = 0, not_found = 0, unnamed = 0, dark = 0, spare = 0, lost = 0;
    std::set<sg::VariantId> needed;
    std::set<std::pair<std::uint16_t, std::string>> names;
    std::string example;
    const auto note = [&](std::size_t& count, const std::string& key) {
        if (count++ == 0 && example.empty()) example = key;
    };
    const auto has = [](const std::vector<sg::VariantId>& list, const sg::VariantId v) { return std::find(list.begin(), list.end(), v) != list.end(); };
    for (std::size_t i = 0; i < in.table_routes(); ++i) {
        const auto id = static_cast<sg::RouteId>(i);
        const auto& r = in.at(id);
        const auto others = sg::other_ways(in, id);
        const auto better = std::count_if(others.begin(), others.end(), [&](const sg::RouteId o) { return o < id; });
        if (better == 0) {
            if (!r.via.empty()) note(unnamed, r.key);
            continue;
        }
        ++ways;
        for (const auto o : others) {
            if (o > id) continue;
            const auto& theirs = in.at(o).buttons;
            std::vector<sg::VariantId> tell;
            for (const auto b : r.buttons)
                if (!has(theirs, b)) tell.push_back(b);
            if (tell.empty()) note(untold, r.key);
            if (tell.size() == 1) needed.insert(tell.front());
        }
        if (r.via.empty() || !r.name.ends_with(" через " + sg::variant_names(in, r.via))) note(unnamed, r.key);
        const auto end = sg::end_of(r);
        check(r.ends_at(end.signal, end.section), what + ": a command can name the end of " + r.key);
        const auto* found = sg::find_route(in, r.start, r.via, end.signal, end.section, r.kind);
        // Another pair of ends under one click (two junction signals of one track) may have a way there of its own.
        if (!found || (found != &r && sg::same_ends(in, *found, r))) note(not_found, r.key + " by " + sg::variant_names(in, r.via) + " gives " + (found ? found->key : "nothing"));
        const auto lit = sg::variants_ahead(in, r.start, r.kind, {});
        for (const auto b : r.via)
            if (!has(lit, b)) note(dark, r.key);
        // Its own piece of track is on the way, and not on a better one's.
        for (const auto b : r.via)
            if (const auto e = in.variants[ix(b)].edge; std::find(r.path.begin(), r.path.end(), e) == r.path.end()) note(lost, r.key);
    }
    for (std::size_t v = 0; v < in.variants.size(); ++v) {
        if (!needed.contains(static_cast<sg::VariantId>(v))) note(spare, in.variants[v].name);
        names.insert({static_cast<std::uint16_t>(in.variants[v].station), in.variants[v].name});
    }
    check(untold == 0, what + ": every way is told from the better ones by a button (" + std::to_string(untold) + " of " + std::to_string(ways) + " not: " + example + ")");
    check(unnamed == 0, what + ": the buttons are in the names of the ways that need them, and only there (" + std::to_string(unnamed) + ": " + example + ")");
    check(not_found == 0, what + ": the start, its buttons and the end give each way back (" + std::to_string(not_found) + " not: " + example + ")");
    check(dark == 0, what + ": each way's buttons are lit from its start (" + std::to_string(dark) + " not: " + example + ")");
    check(lost == 0, what + ": a way runs over its buttons (" + std::to_string(lost) + " not: " + example + ")");
    check(spare == 0, what + ": no button is there for nothing (" + std::to_string(spare) + " of " + std::to_string(in.variants.size()) + ": " + example + ")");
    std::map<sg::StationId, std::size_t> per;
    for (const auto& v : in.variants) check(v.name == "В" + std::to_string(++per[v.station]), what + ": the buttons are numbered from В1 with no gap");
    check(names.size() == in.variants.size(), what + ": no two buttons of a station have one name");
    // Counted again from the same table, the same.
    auto again = in;
    sg::place_variants(again);
    bool same = again.variants.size() == in.variants.size();
    for (std::size_t v = 0; same && v < in.variants.size(); ++v) same = again.variants[v].edge == in.variants[v].edge && again.variants[v].name == in.variants[v].name;
    for (std::size_t i = 0; same && i < in.routes.size(); ++i) same = again.routes[i].name == in.routes[i].name && again.routes[i].via == in.routes[i].via;
    check(same, what + ": the buttons come out the same each time");
}

// Crossovers up and down between two parallel tracks, six times over: many ways between two ends.
void test_variants() {
    Maker m;
    const auto station = m.station("В");
    const int rungs = 6;
    const auto a0 = m.end(0, 0), a1 = m.end(0, 5);
    std::uint32_t prev0 = a0, prev1 = a1;
    int port0 = 0, port1 = 0;
    std::uint32_t first0 = 0, first1 = 0;
    std::vector<std::uint32_t> inner;
    for (int i = 0; i < rungs; ++i) {
        const double x = 1000 + 400.0 * i;
        const auto up_from = m.sw(x, 0);         // lower: its stem west, the way up on its minus
        const auto up_to = m.sw(x + 100, 5);     // upper: its stem east
        const auto down_from = m.sw(x + 200, 5); // upper: its stem west, the way down on its minus
        const auto down_to = m.sw(x + 300, 0);   // lower: its stem east
        const auto p0 = m.piece(prev0, port0, up_from, 0);
        const auto p1 = m.piece(prev1, port1, up_to, 1);
        if (i == 0) {
            first0 = p0;
            first1 = p1;
        } else {
            inner.push_back(p0);
            inner.push_back(p1);
        }
        inner.push_back(m.piece(up_from, 2, up_to, 2, 110));
        inner.push_back(m.piece(up_to, 0, down_from, 0));
        inner.push_back(m.piece(up_from, 1, down_to, 1));
        inner.push_back(m.piece(down_from, 2, down_to, 2, 110));
        prev0 = down_to;
        port0 = 0;
        prev1 = down_from;
        port1 = 1;
    }
    const double far = 1000 + 400.0 * rungs + 2000;
    const auto b0 = m.end(far, 0), b1 = m.end(far, 5);
    const auto last0 = m.piece(prev0, port0, b0, 0);
    const auto last1 = m.piece(prev1, port1, b1, 0);
    using F = sg::SignalFunction;
    m.signal(first0, 500, +1, "Н", F::entry);
    m.signal(first1, 500, +1, "НД", F::entry, true);
    m.signal(last0, 300, -1, "ЧI", F::exit);
    m.signal(last1, 300, -1, "ЧII", F::exit);
    m.signal(last0, 1300, +1, "НI", F::exit);
    m.signal(last1, 1300, +1, "НII", F::exit);
    m.area(station, first0, 500, m.t.pieces[first0].length);
    m.area(station, first1, 500, m.t.pieces[first1].length);
    for (const auto p : inner) m.whole(station, p);
    m.area(station, last0, 0, 1300);
    m.area(station, last1, 0, 1300);
    m.track(station, "I", last0, 300, 1300);
    m.track(station, "II", last1, 300, 1300);
    sg::RouteBuildOptions options;
    const auto t0 = std::chrono::steady_clock::now();
    const auto built = sg::build_route(m.t, m.rs, {}, options);
    const double ms = since(t0);
    check(built.ok(), "the ladder builds: " + built.error);
    if (!built.ok()) return;
    const auto& in = *built.infra;
    const auto& counts = built.report.search.stations[0];
    const auto text = routes_of(in, sg::StationId{0});
    check(in.switches.size() == 24, "its 24 switches stand (" + std::to_string(in.switches.size()) + ")");
    check(has_route(in, "В:Н-IП") && has_route(in, "В:Н-IIП"), "Н leads onto both tracks:" + text);
    // Six crossovers lead up: the best three ways are kept, the main one under the plain name.
    check(has_route(in, "В:Н-IIП в2") && has_route(in, "В:Н-IIП в3") && !has_route(in, "В:Н-IIП в4"), "two variants of Н → IIП and no more:" + text);
    if (const auto id = in.route("В:Н-IIП"); id != sg::RouteId::none) {
        const auto& main = in.at(id);
        check(in.find_route(in.signal("В:Н"), sg::SignalId::none, in.section("В:IIП"), sg::RouteKind::train) == &main, "the main way is the one a request finds");
        if (const auto v = in.route("В:Н-IIП в2"); v != sg::RouteId::none) {
            std::int64_t main_mm = 0, variant_mm = 0;
            for (const auto e : main.path) main_mm += in.edges[e].length_mm;
            for (const auto e : in.at(v).path) variant_mm += in.edges[e].length_mm;
            check(main_mm <= variant_mm, "of ways with as many switches on the minus the shortest is the main one");
        }
        // The three ways up told apart: the second one's name is one button, the third's another.
        const auto second = in.route("В:Н-IIП в2"), third = in.route("В:Н-IIП в3");
        if (second != sg::RouteId::none && third != sg::RouteId::none) {
            const auto &a = in.at(second), &b = in.at(third);
            check(main.via.empty() && main.name == "Н → IIП", "the main way has no button in its name: " + main.name);
            check(a.via.size() == 1 && a.name == "Н → IIП через " + sg::variant_names(in, a.via), "a variant's name says its button: " + a.name);
            check(!b.via.empty() && b.name == "Н → IIП через " + sg::variant_names(in, b.via) && b.name != a.name, "and another's its own: " + b.name);
            check(sg::plain_name(in, a) == "Н → IIП", "the name without it is the main way's");
            check(sg::other_ways(in, second) == std::vector<sg::RouteId>{in.route("В:Н-IIП"), third}, "the other ways, the main one first");
            const auto start = in.signal("В:Н");
            const auto track = in.section("В:IIП");
            check(sg::find_route(in, start, a.via, sg::SignalId::none, track, sg::RouteKind::train) == &a, "the start, the button and the end give the way");
            const auto lit = sg::variants_ahead(in, start, sg::RouteKind::train, {}, sg::SignalId::none, track);
            check(std::find(lit.begin(), lit.end(), a.via.front()) != lit.end(), "its button is lit after the start");
            for (const auto v : lit) check(sg::find_route(in, start, std::vector{v}, sg::SignalId::none, track, sg::RouteKind::train) != &main, "a lit button gives another way than the main one");
        }
    }
    variant_buttons(in, "the ladder");
    // A way off the straight track and back costs four switches on the minus: not kept by default.
    check(!has_route(in, "В:Н-IП в2"), "no detour from the straight way by default:" + text);
    if (const auto id = in.route("В:Н-IП"); id != sg::RouteId::none) check(!in.at(id).diverging, "the main way Н → IП is the straight one");
    check(counts.most_ways > 3 && counts.variants_dropped > 0, "more ways were found than kept (" + std::to_string(counts.most_ways) + ")");
    check(counts.walks_dropped > 0, "walks with too many switches on the minus were cut (" + std::to_string(counts.walks_dropped) + ")");
    check(in.routes.size() < 200, "the table stays small (" + std::to_string(in.routes.size()) + " routes)");
    check(ms < 1000.0, "the ladder builds fast (" + std::to_string(ms) + " ms)");
    // The table by start signal holds every route once.
    std::size_t indexed = 0;
    for (std::size_t i = 0; i < in.signals.size(); ++i)
        for (const auto id : in.routes_from(static_cast<sg::SignalId>(i))) {
            check(in.at(id).start == static_cast<sg::SignalId>(i), "the index names the route's own start");
            ++indexed;
        }
    check(indexed == in.table_routes(), "every route is in the index by its start");
    // A wider allowance lets the detours in; a limit of one keeps the main ways only.
    options.search.variant_slack = 4;
    const auto wide = sg::build_route(m.t, m.rs, {}, options);
    check(wide.ok() && has_route(*wide.infra, "В:Н-IП в2"), "with four more switches allowed, a detour is a variant");
    if (wide.ok())
        if (const auto id = wide.infra->route("В:Н-IП в2"); id != sg::RouteId::none) {
            std::size_t minus = 0;
            for (const auto& w : wide.infra->at(id).switches)
                if (w.minus && !w.flank) ++minus;
            check(minus == 4, "it leaves the straight track once and comes back (" + std::to_string(minus) + " switches on the minus)");
        }
    options.search.max_variants = 1;
    const auto single = sg::build_route(m.t, m.rs, {}, options);
    check(single.ok() && !has_route(*single.infra, "В:Н-IIП в2") && has_route(*single.infra, "В:Н-IIП"), "a limit of one keeps the main ways only");
}

// A wye: three junctions joined in a triangle. One of its legs cannot keep the line's way.
void test_wye() {
    Maker m;
    const auto st = m.station("Г");
    const auto west = m.end(0, 0), east = m.end(3000, 0), north = m.end(1500, 2000);
    const auto a = m.sw(1000, 0), b = m.sw(2000, 0), c = m.sw(1500, 800);
    const auto p_w = m.piece(west, 0, a, 0);
    const auto p_e = m.piece(b, 0, east, 0);
    const auto p_n = m.piece(c, 0, north, 0);
    const auto p_ab = m.piece(a, 1, b, 1);
    const auto p_ac = m.piece(a, 2, c, 1);
    const auto p_bc = m.piece(b, 2, c, 2);
    for (const auto p : {p_w, p_e, p_n, p_ab, p_ac, p_bc}) m.whole(st, p);
    m.track(st, "I", p_ab, 100, 900);
    m.signal(p_w, 500, +1, "Н", sg::SignalFunction::entry);
    const auto built = sg::build_route(m.t, m.rs);
    check(built.ok(), "the wye builds: " + built.error);
    if (!built.ok()) return;
    check(built.report.twists == 1, "one leg of the wye is cut by a twist (" + std::to_string(built.report.twists) + ")");
    check(built.report.slot_errors == 0, "and every point keeps at most two ways each way");
    check(built.report.notes.size() == 1 && built.report.notes[0].find("треугольник") != std::string::npos, "the report says where, in Russian");
    check(built.infra->switches.size() == 3, "its three switches stand");
    // Every edge is found by its place on the track: a train on the cut leg still occupies it.
    std::size_t spans = 0;
    for (const auto& [tdb, list] : built.binding.pieces) spans += list.size();
    check(spans == built.infra->edges.size(), "every edge is found by its place on the track");
}

// A wye whose cut the signals' names move (dispatchers 2026-12-24, Павловск's Ильичёвск-I): the
// main track I between the throats a and b, track 1Б from a up to c, track 2Б from c down to b, the
// line on from c to the north. The union cuts at a's minus, the way of 1Б onto the line west: Ч1Б
// would take the odd way and have no departure. The names say the direction turns at c, where the
// only signal facing the turn is a shunting one: the cut goes there.
//
//                  north
//                    │ ЧБ
//            1Б     <c>     2Б
//      Ч1Б ──/  Н1Б     ЧМ2Б  \── Н2Б
//   ─Н──<a>──────────[I]──────────<b>──Ч─
void test_wye_by_names() {
    Maker m;
    using F = sg::SignalFunction;
    const auto st = m.station("Г");
    // The junctions c, b, a in this order: the union closes the loop at a.
    const auto c = m.sw(3000, 1000), b = m.sw(4000, 0), a = m.sw(2000, 0);
    const auto west = m.end(0, 0), east = m.end(6000, 0), north = m.end(3000, 3000);
    const auto p_w = m.piece(west, 0, a, 0);
    const auto p_e = m.piece(b, 0, east, 0);
    const auto p_n = m.piece(c, 0, north, 0);
    const auto p_ab = m.piece(a, 1, b, 1);
    const auto p_ac = m.piece(a, 2, c, 1);
    const auto p_bc = m.piece(b, 2, c, 2);
    const double leg = m.t.pieces[p_ac].length;
    m.signal(p_w, 1500, +1, "Н", F::entry);
    m.signal(p_e, 500, -1, "Ч", F::entry);
    m.signal(p_n, 500, -1, "ЧБ", F::entry);
    m.signal(p_ab, 1900, +1, "НI", F::exit);
    m.signal(p_ab, 100, -1, "ЧI", F::exit);
    m.signal(p_ac, 100, -1, "Ч1Б", F::exit);
    m.signal(p_ac, leg - 100, +1, "Н1Б", F::exit);
    m.signal(p_bc, 100, -1, "Н2Б", F::exit);
    m.signal(p_bc, leg - 100, +1, "ЧМ2Б", F::shunt);
    m.area(st, p_w, 1500, 2000);
    m.area(st, p_e, 0, 500);
    m.area(st, p_n, 0, 500);
    for (const auto p : {p_ab, p_ac, p_bc}) m.whole(st, p);
    m.track(st, "I", p_ab, 100, 1900);
    m.track(st, "1Б", p_ac, 100, leg - 100);
    m.track(st, "2Б", p_bc, 100, leg - 100);
    const auto built = sg::build_route(m.t, m.rs);
    check(built.ok(), "the wye with names builds: " + built.error);
    if (!built.ok()) return;
    const auto& in = *built.infra;
    const auto& r = built.report;
    check(r.twists == 1 && r.twists_by_names == 1, "one leg cut, the cut moved by the names (" + std::to_string(r.twists) + ", " +
                                                       std::to_string(r.twists_by_names) + ")");
    std::string at_c;
    for (std::size_t i = 0; i < in.switches.size() && i < built.binding.switch_junction.size(); ++i)
        if (built.binding.switch_junction[i] == m.t.nodes[c].tdb) at_c = in.switches[i].number;
    bool noted = false;
    for (const auto& note : r.notes) noted = noted || note.find("стрелку " + at_c + " по минусу") != std::string::npos;
    check(!at_c.empty() && noted, "the cut is at c's minus, the way of 2Б (switch " + at_c + ")");
    const auto g = in.station("Г");
    const auto departs = [&](const std::string& name) {
        const auto s = in.signal("Г:" + name);
        if (s == sg::SignalId::none) return false;
        for (const auto id : in.at(g).routes)
            if (in.at(id).start == s && in.at(id).cls == sg::RouteClass::departure) return true;
        return false;
    };
    const auto ch1 = in.signal("Г:Ч1Б");
    check(ch1 != sg::SignalId::none && in.at(ch1).dir == -1, "Ч1Б serves even trains");
    const auto text = routes_of(in, g);
    for (const auto* name : {"Ч1Б", "Н1Б", "Н2Б", "НI", "ЧI"}) check(departs(name), std::string("a departure from ") + name + " among:" + text);
}

// What the files get wrong and the builder puts right: an area that reaches past its entry
// signal, a repeater read as a block signal in the middle of a track.
void test_repairs() {
    auto l = double_track(false);
    const auto plain = sg::build_route(l.m.t, l.m.rs);
    check(plain.ok(), "the line builds: " + plain.error);
    if (!plain.ok()) return;
    auto& area = l.m.rs.stations[l.a].area[0]; // on the piece of Н: from the signal at 2000 m
    check(area.piece == l.p_in && area.from == 2000.0, "the fixture's first area is the one behind Н");
    area.from = 1500.0;
    l.m.signal(l.p_i, 500, +1, "ПНI", sg::SignalFunction::block);
    const auto built = sg::build_route(l.m.t, l.m.rs);
    check(built.ok(), "the line builds with them: " + built.error);
    if (!built.ok()) return;
    check(built.report.areas_trimmed == 1, "the area is cut at Н (" + std::to_string(built.report.areas_trimmed) + ")");
    check(built.report.signals_repeaters == 1, "the repeater is left out");
    check(built.infra->hash == plain.infra->hash, "and the station is the same as without them");
}

// The author's names: a section renamed, two under one name made one; the diagram's numbers.
void test_names() {
    auto l = double_track(false);
    const auto plain = sg::build_route(l.m.t, l.m.rs);
    check(plain.ok(), "the line builds: " + plain.error);
    if (!plain.ok()) return;
    {
        sg::RouteNames names;
        auto& a = names.stations["А"];
        a.sections.emplace_back("3П", "3АП");
        a.sections.emplace_back("99СП", "нет");
        for (const auto& n : l.m.t.nodes)
            if (n.junction) a.switches.emplace(n.tdb, std::to_string(100 + n.tdb));
        const auto built = sg::build_route(l.m.t, l.m.rs, names);
        check(built.ok(), "the line builds with the author's names: " + built.error);
        if (built.ok()) {
            const auto& in = *built.infra;
            for (const auto& w : in.switches) check(w.number.size() == 3 && w.number[0] == '1', "the switches carry the numbers given: " + w.number);
            check(built.report.switches_unnumbered == 0, "every switch got its number");
            check(built.report.renames_applied == 1 && built.report.renames_lost == 1, "a name for a section that is not there is reported");
            check(section(in, "А:3АП") != nullptr && section(in, "А:3П") == nullptr, "3П is renamed 3АП");
            check(has_route(in, "А:Н-3АП"), "the routes take the section's new name:" + routes_of(in, in.station("А")));
            check(in.hash != plain.infra->hash, "other names, another hash");
        }
    }
    // Two sections under one name are one.
    sg::RouteNames merge;
    merge.stations["А"].sections.emplace_back("1СП", "1-3СП");
    merge.stations["А"].sections.emplace_back("3СП", "1-3СП");
    const auto merged = sg::build_route(l.m.t, l.m.rs, merge);
    check(merged.ok(), "the line builds with two sections made one: " + merged.error);
    if (!merged.ok()) return;
    const auto* joined = section(*merged.infra, "А:1-3СП");
    check(joined && joined->switches.size() == 2 && joined->kind == sg::SectionKind::switch_area, "1-3СП holds both switches");
    check(merged.infra->sections.size() + 1 == plain.infra->sections.size(), "one section fewer");
    const auto again = sg::build_route(l.m.t, l.m.rs, merge);
    check(again.ok() && again.infra->hash == merged.infra->hash, "the build is the same each time");
}

// A train as the server reports it: the edges under it, the head's first. `way` is the
// pieces it runs over (all of them a → b), `head` metres along them.
sg::TrainExtent extent(const sg::RouteBuildResult& built, const sg::RouteTrack& t, const std::vector<std::uint32_t>& way, const double head,
                       const double length) {
    sg::TrainExtent e;
    e.train = sg::TrainId{2001};
    e.number = "2001";
    e.kind = 1;
    e.dir = +1;
    for (double at = head; at >= std::max(head - length, 0.0); at -= 5.0) {
        double left = at;
        for (const auto p : way) {
            if (left <= t.pieces[p].length) {
                const auto edge = built.binding.edge_at(t.pieces[p].tdb, left);
                if (edge != sg::no_edge && std::find(e.edges.begin(), e.edges.end(), edge) == e.edges.end()) e.edges.push_back(edge);
                break;
            }
            left -= t.pieces[p].length;
        }
    }
    return e;
}

// A reception set by a command, the train run in by its extents, the route used and released.
void test_world() {
    auto l = double_track(false, false);
    const auto built = sg::build_route(l.m.t, l.m.rs);
    check(built.ok(), "the one-station line builds: " + built.error);
    if (!built.ok()) return;
    const auto& in = *built.infra;
    sg::World world(built.infra, sg::game_settings(), 7);
    const auto station = in.station("А");
    world.set_control(station, sg::Control::dsp, 1);
    sg::Field field;
    sg::TickOutput out;
    world.tick(field, out);
    sg::Command command;
    command.id = 1;
    command.actor = sg::Actor{1, 1, sg::Role::dsp};
    command.body = sg::SetRoute{in.signal("А:Н"), sg::RouteEnd{sg::SignalId::none, in.section("А:3П")}, sg::RouteKind::train, true, false};
    world.submit(command);
    world.tick(field, out);
    check(out.replies.size() == 1 && out.replies[0].outcome == sg::Outcome::done,
          "Н → 3П is set: " + (out.replies.empty() ? std::string("no reply") : sg::describe(out.replies[0].reasons, in, &world.state())));
    for (int i = 0; i < 40; ++i) world.tick(field, out);
    const auto n = in.signal("А:Н");
    const auto np = in.section("А:НП"), track3 = in.section("А:3П");
    check(world.state().signals[ix(n)].shown == sg::Aspect::two_yellow, "Н shows two yellows onto the side track");
    check(world.state().sections[ix(np)].locked_by != sg::RouteInstanceId::none, "НП is locked by the route");
    check(world.state().sections[ix(in.section("А:IП"))].locked_by == sg::RouteInstanceId::none, "track I is not");
    // Train 2001, 200 m long: from the stretch past Н, over switches 3 and 5 onto track 3.
    const std::vector<std::uint32_t> way{l.p_in, l.p_13, l.p_3};
    bool closed_behind = false;
    for (double head = 1500.0; head <= 3100.0; head += 20.0) {
        field.extents = {extent(built, l.m.t, way, head, 200.0)};
        world.tick(field, out);
        if (head > 2100.0 && head < 2200.0) closed_behind = world.state().signals[ix(n)].shown == sg::Aspect::red;
    }
    check(closed_behind, "Н closes behind the train's head");
    field.extents[0].standing = true;
    for (int i = 0; i < 5; ++i) world.tick(field, out);
    const auto& state = world.state();
    check(state.sections[ix(track3)].occupancy == sg::Occupancy::occupied, "the train stands on track 3");
    check(state.sections[ix(np)].locked_by == sg::RouteInstanceId::none && state.sections[ix(np)].occupancy == sg::Occupancy::free, "НП is free and released");
    for (const auto id : in.at(station).sections)
        if (in.at(id).kind == sg::SectionKind::switch_area) check(state.sections[ix(id)].locked_by == sg::RouteInstanceId::none, in.at(id).name + " is released");
    check(state.from_signal(in, n) == nullptr, "no route stands from Н");
    check(state.trains.size() == 1 && state.trains[0].number == "2001" && state.train_in(track3) != nullptr, "the consoles see train 2001 on track 3");
    // The state saves and loads on the same infrastructure.
    const auto saved = world.save();
    sg::World other(built.infra, sg::game_settings(), 8);
    const auto error = other.load(saved);
    check(error.empty(), "the state loads back: " + error);
    check(sg::state_hash(other.state(), in) == sg::state_hash(world.state(), in), "to the same hash");
}

// A train's place as the game has it (TDB vector nodes and metres) becomes the same edges, the
// head's first, whichever end it runs with; a switch thrown in the field closes the signal over it.
// The infrastructure as the text a console is sent: read back, it is the same graph with the same routes.
void same_graph(const sg::Infrastructure& in, const sg::RouteSearch& search, const std::string& what) {
    const auto text = core::json5::write(sg::infrastructure_value(in, search));
    const auto parsed = core::json5::parse(text);
    check(parsed.ok(), what + ": the infrastructure's text parses");
    if (!parsed.ok()) return;
    std::shared_ptr<sg::Infrastructure> back;
    const auto error = sg::infrastructure_from(*parsed.value, back);
    check(error.empty() && back, what + ": the infrastructure reads back: " + error);
    if (!back) return;
    check(back->hash == in.hash, what + ": the same hash after the text");
    check(back->routes.size() == in.routes.size(), what + ": as many routes (" + std::to_string(back->routes.size()) + " of " + std::to_string(in.routes.size()) + ")");
    bool same = back->routes.size() == in.routes.size() && back->signals.size() == in.signals.size() && back->switches.size() == in.switches.size();
    for (std::size_t i = 0; same && i < in.routes.size(); ++i) {
        const auto &a = in.routes[i], &b = back->routes[i];
        same = a.key == b.key && a.name == b.name && a.start == b.start && a.end_signal == b.end_signal && a.sections == b.sections && a.path == b.path &&
               a.destination == b.destination && a.beyond == b.beyond && a.stretch == b.stretch && a.behind_signal == b.behind_signal && a.buttons == b.buttons &&
               a.via == b.via && a.three_yellows == b.three_yellows;
    }
    // The variant buttons are not in the text: each end places them itself, the same.
    bool buttons = back->variants.size() == in.variants.size();
    for (std::size_t i = 0; buttons && i < in.variants.size(); ++i) {
        const auto &a = in.variants[i], &b = back->variants[i];
        buttons = a.name == b.name && a.station == b.station && a.edge == b.edge;
    }
    check(buttons, what + ": the same variant buttons after the text (" + std::to_string(back->variants.size()) + " of " + std::to_string(in.variants.size()) + ")");
    for (std::size_t i = 0; same && i < in.signals.size(); ++i) {
        const auto &a = in.signals[i], &b = back->signals[i];
        same = a.key == b.key && a.ahead == b.ahead && a.behind == b.behind && a.approach == b.approach && a.next == b.next && a.lenses == b.lenses;
    }
    for (std::size_t i = 0; same && i < in.switches.size(); ++i) same = in.switches[i].pair == back->switches[i].pair && in.switches[i].key == back->switches[i].key;
    for (std::size_t i = 0; same && i < in.stations.size(); ++i)
        same = in.stations[i].routes == back->stations[i].routes && in.stations[i].left == back->stations[i].left && in.stations[i].right == back->stations[i].right &&
               in.stations[i].at_mm == back->stations[i].at_mm;
    check(same, what + ": the routes, the signals' links and the crossovers are the same after the text");
    // A broken text is an error, not a crash.
    auto broken = *parsed.value;
    for (auto& [key, value] : broken.members)
        if (key == "edges" && !value.items.empty()) value.items.front().items.resize(2);
    std::shared_ptr<sg::Infrastructure> none;
    check(!sg::infrastructure_from(broken, none).empty() && !none, what + ": a broken row is refused");
}

void test_text() {
    auto l = double_track(false);
    const sg::RouteBuildOptions options;
    const auto built = sg::build_route(l.m.t, l.m.rs, {}, options);
    check(built.ok(), "the hand-made line builds for the text: " + built.error);
    if (built.ok()) same_graph(*built.infra, options.search, "the hand-made line");
}

// A station with a divided track, derived from its labels and its route's database: from track 1 past the
// route signal НМ onto track 3, or onto part Б of track 2, up to the signal НМ2Б that divides it from part А
// (Krasnodar-1's 1БП–6БП; docs/native-signalling.md, "Route-dividing signals"). The database marks its ways
// «[три желтых]»:
//
//   ─1──Н─[1П]─НМ─<s1>─[2БП]─НМ2Б─[2АП]─Н2А─<s2>─Ч──
//                   \────────[3П]────────Н3──/
//
// `over_minus`: part Б on switch s1's minus, track 3 on its plus; else the other way round.
void test_three_yellows() {
    for (const bool over_minus : {false, true}) {
        const std::string how = over_minus ? "three yellows, over the minus: " : "three yellows, straight: ";
        Maker m;
        using F = sg::SignalFunction;
        const auto w = m.end(0, 0);
        const auto s1 = m.sw(3500, 0); // its stem west
        const auto s2 = m.sw(5700, 0); // its stem east
        const auto e = m.end(8000, 0);
        const int two = over_minus ? 2 : 1, three = over_minus ? 1 : 2;
        const auto p_in = m.piece(w, 0, s1, 0);
        const auto p_2 = m.piece(s1, two, s2, two);
        const auto p_3 = m.piece(s1, three, s2, three, 2210);
        const auto p_out = m.piece(s2, 0, e, 0);
        m.signal(p_in, 1000, +1, "1", F::block);
        m.signal(p_in, 2000, +1, "Н", F::entry);
        m.signal(p_in, 3400, +1, "НМ", F::route);
        m.signal(p_2, 1000, +1, "НМ2Б", F::route);
        m.signal(p_2, 2100, +1, "Н2А", F::exit);
        m.signal(p_3, 2100, +1, "Н3", F::exit);
        m.signal(p_out, 300, -1, "Ч", F::entry);
        const auto label = [&](const std::string& text, const std::uint32_t piece, const double from, const double to) {
            sg::RouteTrack::Mark mark;
            mark.kind = sg::RouteTrack::Mark::Kind::siding;
            mark.text = text;
            mark.spans = {{piece, from, to}};
            m.t.marks.push_back(mark);
        };
        label("Узловая п.1", p_in, 2050, 3350);
        label("Узловая п.2Б", p_2, 100, 950);
        label("Узловая п.2А", p_2, 1050, 2050);
        label("Узловая п.3", p_3, 100, 2050);
        // The database: the tracks' points and the ways between them. The mark on the way onto track 3, whose
        // signal at the end is an exit one, and on a way from the stretch's border mean nothing.
        formats::RouteDatabase database;
        for (const char* number : {"1", "2БП", "2АП", "3П"}) {
            formats::RoutePoint point;
            point.name = number;
            point.type = 2;
            point.station = "Узловая";
            database.points.push_back(point);
        }
        {
            formats::RoutePoint border;
            border.name = "Ч Соседняя";
            border.type = 1;
            border.station = "Узловая";
            database.points.push_back(border);
        }
        const auto way = [&](const std::string& name, const std::string& from, const std::string& to) {
            formats::StationRoute route;
            route.id = static_cast<std::uint32_t>(database.routes.size() + 1);
            route.name = name;
            route.station = "Узловая";
            route.start = from;
            route.end = to;
            database.routes.push_back(route);
        };
        way("НМ => 2БП путь", "1", "2БП");
        way("НМ => 3 путь", "1", "3П");
        way("Н => НМ => 2БП путь", "Ч Соседняя", "2БП");
        const simulation::TrackNetwork network(formats::TrackDatabase{}, formats::TrackSectionLibrary{});
        const auto plain_rs = sg::derive_stations(m.t, network, database);
        check(plain_rs.three_yellows.empty(), how + "no mark in the database, none derived");
        const auto plain = sg::build_route(m.t, plain_rs);
        database.routes[0].name += over_minus ? " [три жёлтых]" : " [три желтых]"; // both spellings are met
        database.routes[1].name += " [Три желтых]";
        database.routes[2].name += " [три желтых]";
        const auto rs = sg::derive_stations(m.t, network, database);
        check(rs.three_yellows.size() == 3, how + "the database's three marks are read (" + std::to_string(rs.three_yellows.size()) + ")");
        const auto built = sg::build_route(m.t, rs);
        check(plain.ok() && built.ok(), how + "the station builds: " + built.error);
        if (!plain.ok() || !built.ok()) return;
        const auto& in = *built.infra;
        const auto station = in.station("Узловая");
        const auto nm = in.signal("Узловая:НМ"), divides = in.signal("Узловая:НМ2Б");
        const auto part = in.section("Узловая:2БП");
        for (const char* key : {"Узловая:Н-1П", "Узловая:НМ-2БП", "Узловая:НМ-3П", "Узловая:НМ2Б-2АП"})
            check(has_route(in, key), how + "route " + key + " among" + routes_of(in, station));
        check(in.three_yellows.size() == 1 && in.three_yellows[0].signal == nm && in.three_yellows[0].part == part,
              how + "the one reception, НМ → 2БП, by the mark and the route signal at its end (" + std::to_string(in.three_yellows.size()) + ")");
        for (const auto& r : in.routes)
            check(r.three_yellows == (r.kind == sg::RouteKind::train && r.start == nm && r.destination == part), how + "the mark is on its routes alone: " + r.key);
        check(plain.infra->three_yellows.empty() && in.hash == plain.infra->hash, how + "the hash is as without the mark: a console before rules 18 takes the line");
        const sg::RouteBuildOptions options;
        same_graph(in, options.search, how + "the text");
        check(core::json5::write(sg::infrastructure_value(*plain.infra, options.search)).find("three_yellows") == std::string::npos &&
                  core::json5::write(sg::infrastructure_value(in, options.search)).find("three_yellows") != std::string::npos,
              how + "the text has the word only where there is such a reception");
        // Shown in the World: НМ's aspect with the routes set one after another, and Н's before it.
        const auto n = in.signal("Узловая:Н");
        if (station == sg::StationId::none || nm == sg::SignalId::none || divides == sg::SignalId::none || n == sg::SignalId::none) return;
        const auto shown = [&](const std::shared_ptr<const sg::Infrastructure>& infra, const char* to, const bool past, const sg::SignalId at) {
            sg::World world(infra, sg::game_settings(), 5);
            world.set_control(station, sg::Control::dsp, 1);
            sg::Field field;
            sg::TickOutput out;
            world.tick(field, out);
            std::uint64_t id = 1;
            const auto set = [&](const sg::SignalId from, const char* onto) {
                sg::Command command;
                command.id = id++;
                command.actor = sg::Actor{1, 1, sg::Role::dsp};
                command.body = sg::SetRoute{from, sg::RouteEnd{sg::SignalId::none, infra->section(onto)}, sg::RouteKind::train, true, false};
                world.submit(command);
                world.tick(field, out);
                check(out.replies.size() == 1 && out.replies[0].outcome == sg::Outcome::done,
                      how + infra->at(from).name + " → " + onto + ": " +
                          (out.replies.empty() ? std::string("no reply") : sg::describe(out.replies[0].reasons, *infra, &world.state())));
                for (int i = 0; i < 80; ++i) world.tick(field, out);
            };
            set(n, "Узловая:1П");
            set(nm, to);
            if (past) set(divides, "Узловая:2АП");
            return world.state().signals[ix(at)].shown;
        };
        using A = sg::Aspect;
        check(shown(built.infra, "Узловая:2БП", false, nm) == A::three_yellow, how + "НМ up to the closed НМ2Б");
        check(shown(built.infra, "Узловая:2БП", false, n) == A::yellow_flashing, how + "Н before it: the yellow flashing");
        check(shown(built.infra, "Узловая:2БП", true, nm) == (over_minus ? A::two_yellow_flashing : A::green), how + "НМ2Б open: as before");
        check(shown(built.infra, "Узловая:3П", false, nm) == (over_minus ? A::yellow : A::two_yellow), how + "НМ onto track 3, marked or not: as before");
        check(shown(plain.infra, "Узловая:2БП", false, nm) == (over_minus ? A::two_yellow : A::yellow), how + "no mark: as before");
        check(sg::lenses_shown(in, nm) == "ЖЗКЖЖ" && sg::lenses_shown(in, divides) == "ЖЗК", how + "НМ is drawn with three yellow lenses, НМ2Б with its own");
    }
}

// The server's own routes are ways on the track; the interlocking is asked the table's routes along them.
void test_way() {
    auto l = double_track(false, true);
    const auto built = sg::build_route(l.m.t, l.m.rs);
    check(built.ok(), "way: the two-station line builds: " + built.error);
    if (!built.ok()) return;
    const auto& in = *built.infra;
    const auto tdb = [&](const std::uint32_t piece) { return l.m.t.pieces[piece].tdb; };
    using Spans = std::vector<sg::WaySpan>;
    const auto names = [&](const sg::Way& w) {
        std::string out;
        for (const auto& s : w.steps) {
            if (!out.empty()) out += "; ";
            if (s.route != sg::RouteId::none) out += in.at(s.route).key;
            else out += "стрелка " + in.at(s.sw).number + (s.minus ? " минус" : " плюс");
        }
        if (w.no_route != sg::SignalId::none) out += " | нет маршрута от " + in.at(w.no_route).key;
        if (w.broken) out += " | разрыв";
        return out;
    };
    // Train 2001 from the stretch (its head 500 m before Н) onto track 3, to Н3.
    const Spans onto3{{tdb(l.p_in), 1500, 2300}, {tdb(l.p_13), 0, 200}, {tdb(l.p_3), 0, 900}};
    const auto a = sg::way_over(in, built.binding, onto3, sg::RouteKind::train, false);
    check(a.steps.size() == 1 && a.steps[0].route == in.route("А:Н-3П") && a.no_route == sg::SignalId::none && !a.broken && a.on_line(),
          "way: from the stretch onto track 3 is the reception Н → 3П: " + names(a));
    // On through the station to the next one's track I: the reception, the departure, the next station's reception.
    auto through = onto3;
    through.back().to = 1010;
    through.push_back({tdb(l.p_56), 0, 200});
    through.push_back({tdb(l.p_out), 0, 5000});
    const auto b = sg::way_over(in, built.binding, through, sg::RouteKind::train, false);
    bool chain = b.steps.size() == 3 && b.no_route == sg::SignalId::none;
    if (chain) {
        const auto& r0 = in.at(b.steps[0].route);
        const auto& r1 = in.at(b.steps[1].route);
        const auto& r2 = in.at(b.steps[2].route);
        chain = r0.key == "А:Н-3П" && r1.start == in.signal("А:Н3") && r1.cls == sg::RouteClass::departure && r2.start == in.signal("Б:Н") &&
                r2.cls == sg::RouteClass::reception;
    }
    check(chain, "way: through the station to the next one's track: three routes in the way's order: " + names(b));
    // A route without a train begins at its signal: the same reception.
    const Spans from_signal{{tdb(l.p_in), 2000, 2300}, {tdb(l.p_13), 0, 200}, {tdb(l.p_3), 0, 900}};
    const auto c = sg::way_over(in, built.binding, from_signal, sg::RouteKind::train, true);
    check(c.steps.size() == 1 && c.steps[0].route == in.route("А:Н-3П"), "way: a route from signal Н (no train) is the same reception: " + names(c));
    // A train past the signal, in the throat: no route covers the way, its switch is thrown by itself.
    const Spans throat{{tdb(l.p_13), 100, 200}, {tdb(l.p_3), 0, 900}};
    const auto d = sg::way_over(in, built.binding, throat, sg::RouteKind::train, false);
    check(d.steps.size() == 1 && d.steps[0].route == sg::RouteId::none && d.steps[0].sw != sg::SwitchId::none && d.steps[0].minus &&
              d.no_route == sg::SignalId::none,
          "way: from the throat onto track 3 is one switch to the minus, no route: " + names(d));
    // No shunting route from an entry signal: the way stops there.
    const auto e = sg::way_over(in, built.binding, onto3, sg::RouteKind::shunting, false);
    check(e.steps.empty() && e.no_route == in.signal("А:Н"), "way: a shunting order past the entry signal has no route: " + names(e));
    // The other way along the same track, from track 3 out past Ч3: the routes of that direction.
    const Spans back{{tdb(l.p_3), 500, 0}, {tdb(l.p_13), 200, 0}, {tdb(l.p_in), 2300, 2050}};
    const auto f = sg::way_over(in, built.binding, back, sg::RouteKind::train, false);
    check(!f.dirs.empty() && f.dirs.front() == -1 && (f.no_route == in.signal("А:Ч3") || (!f.steps.empty() && in.at(f.steps[0].route).start == in.signal("А:Ч3"))),
          "way: run the even way, it is Ч3 that starts its route: " + names(f));
    // Which of these ways stand set by the routes locked now (standing_over), whoever set them.
    using Ids = std::vector<sg::RouteId>;
    const auto over = [&](const sg::Way& w, const Ids& standing) { return sg::standing_over(in, w, standing); };
    const auto reception = in.route("А:Н-3П");
    check(over(a, {reception}) == Ids{reception}, "standing: from the stretch onto track 3 with Н → 3П set");
    check(over(a, {}).empty() && over(d, {}).empty(), "standing: nothing set, nothing stands");
    check(over(c, {reception}) == Ids{reception} && over(d, {reception}) == Ids{reception}, "standing: a way that begins at the signal, or past it in the throat, the same");
    check(over(a, {in.route("А:Н-IП")}).empty(), "standing: a route from the same signal onto another track is not this way's");
    if (chain) {
        const Ids all{b.steps[0].route, b.steps[1].route, b.steps[2].route};
        check(over(b, {all[2], all[0], all[1]}) == all, "standing: a way through two stations over its three routes, in the way's order");
        check(over(b, {all[0], all[1]}).empty() && over(b, {all[0], all[2]}).empty() && over(b, {all[1], all[2]}).empty(), "standing: one of the three missing, the way does not stand");
        // Shorter than what is set: up to the middle of track 3, the reception set.
        const Spans half{{tdb(l.p_in), 1500, 2300}, {tdb(l.p_13), 0, 200}, {tdb(l.p_3), 0, 400}};
        check(over(sg::way_over(in, built.binding, half, sg::RouteKind::train, false), all) == Ids{reception}, "standing: a way that ends inside the route");
    }
    check(over(f, {reception}).empty(), "standing: run the other way, the reception is not its route");
    // Off the line's track.
    const Spans off{{999999, 0, 50}};
    check(!sg::way_over(in, built.binding, off, sg::RouteKind::train, false).on_line(), "way: a way off the graph is not the interlocking's");

    // The steps asked: each route by its own number (a way may be the second of two between the same ends).
    sg::World world(built.infra, sg::game_settings(), 7);
    sg::Field field;
    sg::TickOutput out;
    world.tick(field, out);
    std::uint64_t next = 1;
    for (const auto& s : b.steps) {
        sg::Command command;
        command.id = next++;
        command.actor = sg::Actor{0, 0, sg::Role::server};
        sg::SetRoute ask;
        ask.start = in.at(s.route).start;
        ask.route = s.route;
        check(world.preview(ask).route == s.route, "way: the preview of a route by its number finds it: " + in.at(s.route).key);
        command.body = ask;
        world.submit(command);
    }
    world.tick(field, out);
    std::size_t set = 0;
    for (const auto& reply : out.replies)
        if (reply.outcome == sg::Outcome::done || reply.outcome == sg::Outcome::queued) ++set;
    std::size_t live = 0;
    for (const auto& inst : world.state().routes)
        for (const auto& s : b.steps)
            if (inst.route == s.route) ++live;
    check(set == 3 && live == 3, "way: the three routes are asked by their numbers and stand (" + std::to_string(set) + " answered, " + std::to_string(live) + " live)");
    sg::Command wrong;
    wrong.id = next++;
    wrong.actor = sg::Actor{0, 0, sg::Role::server};
    sg::SetRoute other;
    other.start = in.signal("А:Ч3");
    other.route = in.route("А:Н-3П");
    wrong.body = other;
    world.submit(wrong);
    world.tick(field, out);
    check(out.replies.size() == 1 && out.replies[0].outcome == sg::Outcome::refused, "way: a route's number with another signal for its start is refused");
    // The command's text keeps the number, by the route's key.
    sg::Command written;
    written.body = sg::SetRoute{in.signal("А:Н"), {}, sg::RouteKind::train, true, false, in.route("А:Н-3П")};
    sg::Command read;
    const auto error = sg::command_from(sg::command_value(written, in), in, read);
    const auto* got = std::get_if<sg::SetRoute>(&read.body);
    check(error.empty() && got && got->route == in.route("А:Н-3П"), "way: the command's text keeps the route's number: " + error);
}

// A way that begins inside a route set for its train, past the route's signal (testers' question of
// 2026-12-26, Краснодар-1 — Краснодар-2: a way drawn on for a train in the throat was a shunting one,
// and the exit signal onto the stretch opened with the lunar white alone).
void test_way_inside_a_route() {
    auto l = double_track(true, true); // М1 stands between Н and the throat
    const auto built = sg::build_route(l.m.t, l.m.rs);
    check(built.ok(), "way in a route: the line builds: " + built.error);
    if (!built.ok()) return;
    const auto& in = *built.infra;
    const auto tdb = [&](const std::uint32_t piece) { return l.m.t.pieces[piece].tdb; };
    using Spans = std::vector<sg::WaySpan>;
    const auto reception = in.route("А:Н-3П");
    check(reception != sg::RouteId::none, "way in a route: Н → 3П is in the table");
    if (reception == sg::RouteId::none) return;
    // The head past Н and short of М1, on through track 3 onto the stretch.
    const Spans on{{tdb(l.p_in), 2050, 2300}, {tdb(l.p_13), 0, 200}, {tdb(l.p_3), 0, 1010}, {tdb(l.p_56), 0, 200}, {tdb(l.p_out), 0, 2000}};
    const auto bare = sg::way_over(in, built.binding, on, sg::RouteKind::train, false);
    check(bare.no_route == in.signal("А:М1") && bare.under == sg::RouteId::none, "way in a route: with no route set, the train stands before a shunting signal");
    const std::vector<sg::RouteId> standing{reception};
    const auto w = sg::way_over(in, built.binding, on, sg::RouteKind::train, false, standing);
    check(w.under == reception && w.no_route == sg::SignalId::none && !w.broken && w.steps.size() == 2 && w.steps[0].route == reception &&
              w.steps[1].route != sg::RouteId::none && in.at(w.steps[1].route).start == in.signal("А:Н3") &&
              in.at(w.steps[1].route).cls == sg::RouteClass::departure,
          "way in a route: the rest of the reception, then the departure from Н3 as a train");
    // Its end inside the same route: that route alone, no switch thrown by itself.
    const Spans within{{tdb(l.p_in), 2050, 2300}, {tdb(l.p_13), 0, 200}, {tdb(l.p_3), 0, 500}};
    const auto part = sg::way_over(in, built.binding, within, sg::RouteKind::train, false, standing);
    check(part.under == reception && part.steps.size() == 1 && part.no_route == sg::SignalId::none, "way in a route: its end on the route's track is that route alone");
    // Another way than the route's: the route is not the way's.
    const Spans aside{{tdb(l.p_in), 2050, 2300}, {tdb(l.p_13), 0, 200}, {tdb(l.p_i), 0, 800}};
    check(sg::way_over(in, built.binding, aside, sg::RouteKind::train, false, standing).under == sg::RouteId::none, "way in a route: a way that leaves the route is not inside it");
    // Before its signal, and the other way along the same track: not inside it either.
    const Spans before{{tdb(l.p_in), 1500, 2300}, {tdb(l.p_13), 0, 200}, {tdb(l.p_3), 0, 900}};
    const auto whole = sg::way_over(in, built.binding, before, sg::RouteKind::train, false, standing);
    check(whole.under == sg::RouteId::none && whole.steps.size() == 1 && whole.steps[0].route == reception, "way in a route: before Н it is the reception itself, asked as ever");
    const Spans back{{tdb(l.p_3), 500, 0}, {tdb(l.p_13), 200, 0}};
    check(sg::way_over(in, built.binding, back, sg::RouteKind::train, false, standing).under == sg::RouteId::none, "way in a route: run the other way it is not in it");
    // A way from a signal is no train's: it keeps to the signal's own routes.
    const Spans from{{tdb(l.p_in), 2000, 2300}, {tdb(l.p_13), 0, 200}, {tdb(l.p_3), 0, 900}};
    const auto free = sg::way_over(in, built.binding, from, sg::RouteKind::train, true, standing);
    check(free.under == sg::RouteId::none && free.steps.size() == 1 && free.steps[0].route == reception, "way in a route: a way from the signal is not under the train");
}

void test_occupancy() {
    auto l = double_track(false, false);
    const auto built = sg::build_route(l.m.t, l.m.rs);
    check(built.ok(), "occupancy: the one-station line builds: " + built.error);
    if (!built.ok()) return;
    const auto& in = *built.infra;
    const sg::OccupancyBuilder builder(in, built.binding);
    const std::vector<std::uint32_t> way{l.p_in, l.p_13, l.p_3};
    // The train's place: from `head - length` to `head` along the way, every piece run a → b.
    const auto place = [&](const double head, const double length, const bool rear_first) {
        sg::TrainPlace p;
        p.train = sg::TrainId{2001};
        p.number = "2001";
        p.kind = 1;
        p.rear_first = rear_first;
        double from = std::max(head - length, 0.0), at = 0.0;
        for (const auto piece : way) {
            const double len = l.m.t.pieces[piece].length;
            const double low = std::max(from - at, 0.0), high = std::min(head - at, len);
            if (high > low) p.spans.push_back({l.m.t.pieces[piece].tdb, low, high, true});
            at += len;
        }
        return p;
    };
    std::size_t same = 0, tried = 0;
    for (double head = 300.0; head <= 3100.0; head += 35.0) {
        const auto sampled = extent(built, l.m.t, way, head, 200.0);
        const auto e = builder.extent(place(head, 200.0, false));
        ++tried;
        auto a = sampled.edges, b = e.edges;
        std::sort(a.begin(), a.end());
        std::sort(b.begin(), b.end());
        if (a == b && !e.edges.empty() && e.edges.front() == sampled.edges.front() && e.dir == +1) ++same;
    }
    check(same == tried, "occupancy: a train's place gives the edges under it, the head's first (" + std::to_string(same) + " of " + std::to_string(tried) + ")");
    const auto ahead = builder.extent(place(2400.0, 200.0, false)), back = builder.extent(place(2400.0, 200.0, true));
    check(back.dir == -1 && !back.edges.empty() && back.edges.front() == ahead.edges.back() && back.edges.back() == ahead.edges.front(),
          "occupancy: running rear first its head is its rear end and its direction the other");
    // Several trains on one track: their places grow to the right, whichever way each runs, and those
    // standing close up too (a locomotive and the cars it left: their heads at one point).
    {
        const auto behind = builder.extent(place(2300.0, 100.0, true)), left = builder.extent(place(2400.0, 100.0, false));
        const auto right = builder.extent(place(2500.0, 100.0, true)), front = builder.extent(place(2560.0, 40.0, false));
        check(behind.at_mm < left.at_mm && left.at_mm < right.at_mm && right.at_mm < front.at_mm,
              "occupancy: trains on one track are placed in the order they stand");
        check(std::llabs(right.at_mm - left.at_mm - 100000) <= 2000, "occupancy: and as far from each other as they are (" + std::to_string(right.at_mm - left.at_mm) + " mm)");
    }
    sg::TrainPlace off;
    off.train = sg::TrainId{7};
    off.spans.push_back({999999, 0.0, 50.0, true});
    check(builder.extent(off).edges.empty(), "occupancy: a train off the graph takes no edge");
    check(sg::train_kind_of_number(2001) == 1 && sg::train_kind_of_number(302) == 0 && sg::train_kind_of_number(6402) == 2 &&
              sg::train_kind_of_number(0, 1) == 1 && sg::train_kind_of_number(4501) == 4,
          "occupancy: a train's kind by its number");
    // Every switch of the binding names its two ways.
    bool ways = built.binding.switch_ways.size() == in.switches.size();
    for (const auto& w : built.binding.switch_ways) ways = ways && w[0] != w[1];
    check(ways, "the binding names each switch's plus and minus way");

    // The field's throw: the world starts where the game's points lie, and a switch moved under an open signal closes it.
    sg::World world(built.infra, sg::game_settings(), 3);
    const auto station = in.station("А");
    const auto n = in.signal("А:Н");
    const auto* route = in.find_route(n, sg::SignalId::none, in.section("А:3П"), sg::RouteKind::train);
    check(route != nullptr && !route->switches.empty(), "occupancy: Н → 3П has switches");
    if (!route) return;
    // The route's switches already lie its way: no throw, the signal opens at once.
    for (const auto& w : route->switches) world.set_switch(w.sw, w.minus);
    sg::Field field;
    sg::TickOutput out;
    world.tick(field, out);
    sg::Command command;
    command.id = 1;
    command.actor = sg::Actor{0, 0, sg::Role::server};
    command.body = sg::SetRoute{n, sg::RouteEnd{sg::SignalId::none, in.section("А:3П")}, sg::RouteKind::train, true, false};
    world.submit(command);
    world.tick(field, out);
    world.tick(field, out);
    check(world.state().signals[ix(n)].shown != sg::Aspect::red, "the switches set at the start as the game has them: Н opens with no throw");
    (void)station;
    const auto first = route->switches.front();
    field.thrown = {{first.sw, !first.minus}};
    world.tick(field, out);
    field.thrown.clear();
    world.tick(field, out);
    check(world.state().switches[ix(first.sw)].minus == !first.minus, "a switch thrown in the field lies where the field says");
    check(world.state().signals[ix(n)].shown == sg::Aspect::red, "and the signal over it closes");
    // A train whose place is not known for sure (its player went silent on the move): its sections are unknown.
    auto silent = place(3000.0, 200.0, false);
    silent.certain = false;
    builder.build(std::vector<sg::TrainPlace>{silent}, field);
    world.tick(field, out);
    check(world.state().sections[ix(in.section("А:3П"))].occupancy == sg::Occupancy::unknown, "a silent train's sections are unknown, not occupied");
}

// The tracks with no overhead wire (signalling/route_wire.hpp, 2026-12-27): the scraps of the data's
// wire out, and the places on a diagram.
void test_wire() {
    using Runs = std::vector<std::vector<std::array<double, 2>>>;
    // A line 0-1-2-3 of switches at 1 and 2, a siding off 1 to a buffer stop 4, a short spur off 2 to 5.
    sg::RouteTrack track;
    const auto node = [&](const bool junction) {
        sg::RouteTrack::Node n;
        n.junction = junction;
        track.nodes.push_back(n);
    };
    for (const bool junction : {false, true, true, false, false, false}) node(junction);
    const auto piece = [&](const std::uint32_t tdb, const std::uint32_t a, const std::uint32_t b, const double length) {
        sg::RouteTrack::Piece p;
        p.tdb = tdb;
        p.a = a;
        p.b = b;
        p.length = length;
        track.pieces.push_back(p);
    };
    piece(10, 0, 1, 500.0);
    piece(11, 1, 2, 400.0);
    piece(12, 2, 3, 500.0);
    piece(13, 1, 4, 300.0);
    piece(14, 2, 5, 40.0);
    const auto smooth = [&](Runs runs) {
        sg::smooth_bare(track, runs);
        return runs;
    };
    const auto metres = [](const Runs& runs, const std::size_t p) {
        double sum = 0.0;
        for (const auto& r : runs[p]) sum += r[1] - r[0];
        return sum;
    };
    {
        const auto out = smooth({{}, {}, {}, {{0.0, 300.0}}, {}});
        check(metres(out, 3) == 300.0 && metres(out, 0) + metres(out, 1) + metres(out, 2) + metres(out, 4) == 0.0, "a siding with no wire is bare whole, the line is not");
    }
    {
        const auto out = smooth({{{200.0, 230.0}}, {}, {}, {}, {}});
        check(metres(out, 0) == 0.0, "a gap of 30 m in the wire is no track without one");
        const auto over = smooth({{{470.0, 500.0}}, {{0.0, 45.0}}, {}, {}, {}});
        check(metres(over, 0) == 30.0 && metres(over, 1) == 45.0, "two gaps that meet at a switch are one of 75 m");
        const auto end = smooth({{}, {}, {}, {{260.0, 300.0}}, {}});
        check(metres(end, 3) == 0.0, "the wire's end before a buffer stop is not hatched");
        const auto spur = smooth({{}, {}, {}, {}, {{0.0, 40.0}}});
        check(metres(spur, 4) == 40.0, "a spur of 40 m with no wire at all is");
    }
    {
        // The wire over the switch reaches 25 m into the siding.
        const auto out = smooth({{}, {}, {}, {{25.0, 300.0}}, {}});
        check(metres(out, 3) == 300.0, "a bare siding is hatched from its switch");
        const auto half = smooth({{}, {}, {}, {{150.0, 300.0}}, {}});
        check(metres(half, 3) == 150.0 && half[3].front()[0] == 150.0, "a wire that ends half-way ends half-way");
        const auto scrap = smooth({{}, {}, {}, {{0.0, 100.0}, {120.0, 300.0}}, {}});
        check(scrap[3].size() == 1 && metres(scrap, 3) == 300.0, "20 m of wire amid a bare siding is a scrap");
    }

    // On the diagram: by the drawn piece's metres, its corners too, either way about; joined where straight.
    diagram::BuildResult built;
    const auto draw_piece = [&](const diagram::Point a, const diagram::Point b, const std::uint32_t tdb, const double from, const double to, const int stretch = 0) {
        diagram::TrackPiece t;
        t.a = a;
        t.b = b;
        t.stretch_dir = stretch;
        built.layout.tracks.push_back(t);
        auto& s = built.source.pieces.emplace_back();
        s.edge = 1;
        s.tdb = tdb;
        s.from = from;
        s.to = to;
        if (stretch != 0) s.edge = diagram::no_edge;
    };
    draw_piece({-3, 0}, {0, 0}, 0, 0.0, 0.0, -1);   // the stretch's arrow
    draw_piece({0, 0}, {10, 0}, 20, 0.0, 500.0);    // bare to its middle
    draw_piece({10, 0}, {20, 0}, 21, 400.0, 0.0);   // the node runs the other way; bare past 100 m of it
    draw_piece({20, 0}, {22, 2}, 22, 0.0, 300.0);   // a corner: one place on the track between the two
    draw_piece({22, 2}, {30, 2}, 22, 0.0, 300.0);
    sg::RouteWire wire;
    wire.cover = diagram::WireCover::parts;
    wire.bare[20] = {{0.0, 250.0}};
    wire.bare[21] = {{100.0, 400.0}};
    wire.bare[22] = {{0.0, 300.0}};
    const auto lines = sg::bare_lines(built, wire);
    const auto has = [&](const diagram::Point a, const diagram::Point b) {
        return std::any_of(lines.begin(), lines.end(), [&](const diagram::BareLine& l) {
            return std::hypot(l.a.x - a.x, l.a.y - a.y) < 1e-6 && std::hypot(l.b.x - b.x, l.b.y - b.y) < 1e-6;
        });
    };
    check(lines.size() == 5 && has({0, 0}, {5, 0}) && has({10, 0}, {17.5, 0}) && has({20, 0}, {22, 2}) && has({22, 2}, {30, 2}) && has({-3, 0}, {0, 0}),
          "the wire's ends lie on the diagram by the metres, and the stretch's arrow is as the track at the border (" + std::to_string(lines.size()) + " lines)");
    wire.cover = diagram::WireCover::none;
    check(sg::bare_lines(built, wire).empty(), "a route with no wire at all hatches nothing");
}

// ---------------------------------------------------------------- with the game's files

struct Loaded {
    std::shared_ptr<const sg::RouteLine> line;
    std::shared_ptr<const simulation::TrackNetwork> network;
    float route_limit = 0.0f; // the route's own speed limit, m/s
    double load_ms = 0.0;
    std::string error;
};

Loaded load(const std::filesystem::path& root, const std::string& route_name, const sg::RouteBuildOptions& options = {}) {
    Loaded out;
    const auto t0 = std::chrono::steady_clock::now();
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    vfs.build_index();
    const auto route = core::VirtualPath::parse("ROUTES/" + route_name);
    std::string error;
    auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
    if (!network) {
        out.error = "the route's track does not load: " + error;
        return out;
    }
    const auto database = formats::load_route_database(vfs, *route);
    const auto wire = simulation::Electrification::load(vfs, *route, *network);
    out.load_ms = since(t0);
    auto built = sg::build_route_line(*network, database, {}, options, nullptr, wire.get());
    if (!built.ok()) {
        out.error = built.error;
        return out;
    }
    out.line = std::move(built.line);
    if (const auto definition = formats::load_route_definition(vfs, *route); definition.ok()) out.route_limit = definition.speed_limit;
    out.network = std::move(network);
    return out;
}

// The trainer on the real route (openrts-arm «Файл» → «Маршрут RTS…»): the line the consoles take, run
// by the trainer's own simulator in place of a server. The automation keeps the stations nobody
// holds, the person's station takes his routes, the trainer's trains come from the line's ends and
// run by the signals.
void trainer_on_route(const std::shared_ptr<const sg::sim::Line>& console) {
    namespace sim = sg::sim;
    // As the program hands it to the trainer: its own line, not a server's.
    auto own = std::make_shared<sim::Line>(*console);
    own->route.clear();
    own->scenario = {};
    const std::shared_ptr<const sim::Line> line = own;
    const auto& in = *line->infra;
    sim::Simulator simulator(line, line->scenario);
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 600; ++i) simulator.step();
    const double idle_ms = since(t0);
    const std::size_t automatic = simulator.world().state().routes.size();
    check(automatic > 0, "the trainer's automation sets the through routes of the stations nobody holds");
    const std::string at = "Титаровка";
    const auto station = in.station(at);
    check(station != sg::StationId::none, "the route has Титаровка");
    if (station == sg::StationId::none) return;
    sim::SimAction hold;
    hold.kind = sim::SimAction::Kind::set_control;
    hold.object = at;
    hold.control = sg::Control::dsp;
    hold.user = sim::player_user;
    simulator.act(hold);
    simulator.step();
    const auto& taken = simulator.world().state().stations[ix(station)];
    check(taken.control == sg::Control::dsp && taken.user == sim::player_user, "the person holds Титаровка");
    // The person's own route there: a shunting route from the first shunting signal that has one, by hand.
    const sg::Actor dsp{sim::player_user, 1, sg::Role::dsp};
    std::string asked;
    std::uint64_t command = 0;
    for (const auto rid : in.at(station).routes) {
        const auto& r = in.at(rid);
        if (r.kind != sg::RouteKind::shunting || r.beyond_entry || r.destination == sg::SectionId::none) continue;
        if (!simulator.world().preview(sg::SetRoute{r.start, sg::RouteEnd{sg::SignalId::none, r.destination}, sg::RouteKind::shunting, false, false}).reasons.empty())
            continue;
        asked = r.name;
        command = simulator.submit(dsp, sg::SetRoute{r.start, sg::RouteEnd{sg::SignalId::none, r.destination}, sg::RouteKind::shunting, false, false}, {}, 0);
        break;
    }
    check(command != 0, "Титаровка has a shunting route that can be set");
    bool done = false;
    for (const auto& reply : simulator.step().world.replies) done = done || (reply.command == command && reply.outcome == sg::Outcome::done);
    check(done, "the person's route " + asked + " is set by the trainer's interlocking");
    // A train from each end of the line.
    for (const int dir : {+1, -1}) {
        sim::SimAction add;
        add.kind = sim::SimAction::Kind::add_train;
        add.train.number = dir > 0 ? "2001" : "2002";
        add.train.kind = 1;
        add.train.dir = static_cast<std::int8_t>(dir);
        add.train.length_m = 600;
        add.train.speed_kmh = 70;
        simulator.act(add);
    }
    t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 6000; ++i) simulator.step();
    const double busy_ms = since(t0);
    std::string where;
    std::size_t entered = 0;
    for (const auto& t : simulator.trains()) {
        const auto& sec = in.at(in.edges[t.edges.front()].section);
        where += " " + t.number + " in " + sec.key;
        // Ten minutes on: off the line's first block section, on the line.
        entered += sec.station != sg::StationId::none || sec.kind == sg::SectionKind::block ? 1 : 0;
    }
    check(simulator.trains().size() == 2 && entered == 2, "the trainer's trains come from both ends of the line and run on it:" + where);
    std::printf("  the trainer on the route: %zu routes set by its automation; 600 idle ticks in %.0f ms, 6000 with two trains in %.0f ms; after ten "
                "minutes:%s\n",
                automatic, idle_ms, busy_ms, where.c_str());
    check(busy_ms < 6000.0, "the trainer runs the route faster than its time (a tick is a tenth of a second)");
    // A shunting engine sent into Краснодар-1's dead end 57 (277 m) by a shunting route, as the
    // trainer's ДСП does (testers 2026-12-23): alone it stands on 57 only; with a freight train's
    // 400 m, as the new train's form gave every kind, its body lies back over switches 7 and 9.
    const auto k1 = in.station("Краснодар-1");
    sg::SectionId dead_end = sg::SectionId::none;
    if (k1 != sg::StationId::none)
        for (const auto s : in.at(k1).sections)
            if (in.at(s).name == "57П") dead_end = s;
    check(dead_end != sg::SectionId::none, "Краснодар-1 has its track 57");
    if (dead_end == sg::SectionId::none) return;
    const auto occupied_with = [&](const int length_m) {
        sim::Simulator one(line, line->scenario);
        sim::SimAction take = hold;
        take.object = "Краснодар-1";
        one.act(take);
        one.step();
        const sg::Actor me{sim::player_user, 1, sg::Role::dsp};
        for (const auto rid : in.at(k1).routes) {
            const auto& r = in.at(rid);
            if (r.kind != sg::RouteKind::shunting || r.destination != dead_end || r.start == sg::SignalId::none) continue;
            const auto& from = in.at(r.start);
            if (from.behind == sg::SectionId::none) continue;
            sim::SimAction add;
            add.kind = sim::SimAction::Kind::add_train;
            add.train.number = "7014";
            add.train.kind = 3;
            add.train.dir = from.dir;
            add.train.length_m = length_m;
            add.train.speed_kmh = 40;
            add.train.where = in.at(from.behind).key;
            one.act(add);
            one.step();
            const sg::SetRoute set{r.start, sg::RouteEnd{sg::SignalId::none, r.destination}, sg::RouteKind::shunting, false, false};
            if (!one.world().preview(set).reasons.empty()) continue;
            one.submit(me, set, {}, 0);
            for (int i = 0; i < 6000; ++i) one.step();
            std::string names = r.name + ":";
            for (const auto s : in.at(k1).sections)
                if (one.world().state().sections[ix(s)].occupancy != sg::Occupancy::free) names += " " + in.at(s).name;
            return names;
        }
        return std::string("no shunting route into 57 could be set");
    };
    const auto alone = occupied_with(20), long_one = occupied_with(400);
    check(alone.find(" 57П") != std::string::npos && alone.find("7СП") == std::string::npos && alone.find("9СП") == std::string::npos,
          "a shunting engine alone sent into Краснодар-1's 57 stands on it only: " + alone);
    check(long_one.find(" 57П") != std::string::npos && long_one.find(" 7СП") != std::string::npos && long_one.find(" 9СП") != std::string::npos,
          "400 m sent there lie back over switches 7 and 9: " + long_one);
    std::printf("  Краснодар-1's dead end 57: 20 m %s; 400 m %s\n", alone.c_str(), long_one.c_str());
}

struct Timing {
    double tick_idle_us = 0.0, tick_busy_us = 0.0;
    std::size_t snapshot_fresh = 0, snapshot_busy = 0, trains = 0;
    std::size_t routes_set = 0, routes_asked = 0;
    std::map<std::string, std::size_t> refusals;
};

// The World on the line: its tick with nothing on it, then with a train on every tenth
// track and a reception asked at every entry signal; the snapshot's size.
Timing time_world(const sg::RouteLine& line) {
    Timing timing;
    const auto& in = *line.infra;
    sg::World world(line.infra, sg::game_settings(), 1);
    for (std::size_t i = 0; i < in.stations.size(); ++i) world.set_control(static_cast<sg::StationId>(i), sg::Control::dsp, 1);
    sg::Field field;
    sg::TickOutput out;
    world.tick(field, out);
    timing.snapshot_fresh = sg::canonical_text(world.save()).size();
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 2000; ++i) world.tick(field, out);
    timing.tick_idle_us = since(t0) * 1000.0 / 2000.0;
    std::uint64_t train = 1;
    for (std::size_t si = 0; si < in.stations.size(); ++si) {
        const auto& tracks = in.stations[si].tracks;
        for (std::size_t k = 1; k < tracks.size(); k += 10) {
            sg::TrainExtent e;
            e.train = static_cast<sg::TrainId>(train);
            e.number = std::to_string(2000 + train * 2 - 1);
            e.kind = 1;
            e.dir = +1;
            e.standing = true;
            e.edges = in.at(tracks[k].section).edges;
            field.extents.push_back(std::move(e));
            ++train;
        }
    }
    timing.trains = field.extents.size();
    world.tick(field, out);
    std::uint64_t command_id = 1;
    for (std::size_t si = 0; si < in.stations.size(); ++si)
        for (const auto id : in.stations[si].signals) {
            if (in.at(id).kind != sg::SignalKind::entry) continue;
            for (const auto rid : in.routes_from(id)) {
                const auto& r = in.at(rid);
                if (r.cls != sg::RouteClass::reception) continue;
                sg::Command c;
                c.id = command_id++;
                c.actor = sg::Actor{1, 1, sg::Role::dsp};
                c.body = sg::SetRoute{id, sg::RouteEnd{sg::SignalId::none, r.destination}, sg::RouteKind::train, false, false};
                world.submit(c);
                ++timing.routes_asked;
                break;
            }
        }
    world.tick(field, out);
    for (const auto& reply : out.replies) {
        if (reply.outcome == sg::Outcome::done) ++timing.routes_set;
        else ++timing.refusals[sg::describe(reply.reasons, in, &world.state())];
    }
    for (int i = 0; i < 100; ++i) world.tick(field, out);
    timing.snapshot_busy = sg::canonical_text(world.save()).size();
    t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 2000; ++i) world.tick(field, out);
    timing.tick_busy_us = since(t0) * 1000.0 / 2000.0;
    return timing;
}

void print_station(const sg::RouteLine& line, const std::string& name) {
    const auto& in = *line.infra;
    const auto id = in.station(name);
    if (id == sg::StationId::none) {
        std::printf("no station %s\n", name.c_str());
        return;
    }
    const auto& st = in.at(id);
    std::printf("\n%s: sections\n", st.name.c_str());
    for (const auto sid : st.sections) {
        const auto& s = in.at(sid);
        std::int64_t mm = 0;
        for (const auto e : s.edges) mm += in.edges[e].length_mm;
        std::string switches;
        for (const auto w : s.switches) switches += " " + in.at(w).number;
        std::printf("  %-14s %-6s %7.1f m  %zu edges%s%s%s%s\n", s.name.c_str(),
                    s.kind == sg::SectionKind::track ? "track" : s.kind == sg::SectionKind::block ? "block" : "switch", static_cast<double>(mm) / 1000.0,
                    s.edges.size(), s.track.empty() ? "" : "  track ", s.track.c_str(), switches.empty() ? "" : "  switches", switches.c_str());
    }
    std::printf("%s: signals\n", st.name.c_str());
    static const char* const kinds[] = {"entry", "exit", "block", "shunt", "route"};
    for (const auto gid : st.signals) {
        const auto& g = in.at(gid);
        std::printf("  %-10s %-5s %-4s%s  behind %s, ahead %s; routes %zu\n", g.name.c_str(), kinds[static_cast<int>(g.kind)], g.dir > 0 ? "odd" : "even",
                    g.wrong_track ? " wrong-track" : "", g.behind == sg::SectionId::none ? "-" : in.at(g.behind).name.c_str(),
                    g.ahead == sg::SectionId::none ? "-" : in.at(g.ahead).name.c_str(), in.routes_from(gid).size());
    }
    std::printf("%s: routes\n", st.name.c_str());
    for (const auto rid : st.routes) {
        const auto& r = in.at(rid);
        std::int64_t mm = 0;
        for (const auto e : r.path) mm += in.edges[e].length_mm;
        std::size_t minus = 0;
        for (const auto& w : r.switches)
            if (w.minus && !w.flank) ++minus;
        std::printf("  %-44s %-9s %6.0f m, %2zu sections, %2zu switches (%zu on the minus)\n", r.key.c_str(),
                    r.cls == sg::RouteClass::reception ? "reception" : r.cls == sg::RouteClass::departure ? "departure" : "shunting",
                    static_cast<double>(mm) / 1000.0, r.sections.size(), r.switches.size(), minus);
    }
}

void print_report(const Loaded& loaded, const std::string& route_name) {
    const auto& line = *loaded.line;
    const auto& in = *line.infra;
    const auto& r = line.report;
    std::printf("%s: loaded in %.0f ms; derived in %.0f ms, diagrams in %.0f ms, the infrastructure and its routes in %.0f ms\n", route_name.c_str(),
                loaded.load_ms, line.derive_ms, line.diagrams_ms, line.build_ms);
    std::printf("  %.1f km of track; nodes %zu, edges %zu, sections %zu (tracks %zu, switches' %zu, blocks %zu), switches %zu, signals %zu, routes %zu\n",
                r.total_km, r.nodes, r.edges, r.sections, r.track_sections, r.switch_sections, r.block_sections, r.switches, r.signals, r.routes);
    std::printf("  stations %zu (left out %zu), stretches %zu with %zu tracks; crossovers %zu; hash %s\n", r.stations, r.stations_empty, r.stretches,
                r.stretch_tracks, r.search.pairs, in.hash.c_str());
    std::printf("  signals: taken %zu, no name %zu, no function %zu, repeaters %zu, doubled %zu, renamed %zu, made (ALS borders) %zu, off every station %zu\n",
                r.signals_named, r.signals_unnamed, r.signals_other, r.signals_repeaters, r.signals_doubled, r.renamed_signals, r.signals_made,
                r.signals_off_station);
    std::printf("  direction classes %zu, twists %zu (moved by names %zu), bad junctions %zu, slot errors %zu; switches off every area %zu, with no number %zu\n",
                r.orientation_classes, r.twists, r.twists_by_names, r.bad_junctions, r.slot_errors, r.switches_off_station, r.switches_unnumbered);
    std::printf("  borders with no entry signal %zu, stations joined with no stretch %zu, areas cut at an entry signal %zu; renames applied %zu, lost %zu\n",
                r.borders_unsignalled, r.borders_joined, r.areas_trimmed, r.renames_applied, r.renames_lost);
    std::printf("  diamond crossings %zu, left out (off the graph) %zu\n", r.diamonds, r.diamonds_left_out);
    std::printf("\n  %-28s %4s %4s %4s %4s %5s %5s %5s %5s %5s  %s\n", "station", "sw", "sig", "sect", "trk", "rec", "dep", "shunt", "var", "cut",
                "most ways between two ends; walks cut");
    std::size_t total = 0;
    for (std::size_t i = 0; i < in.stations.size(); ++i) {
        const auto& st = in.stations[i];
        const auto& c = r.search.stations[i];
        total += st.routes.size();
        std::printf("  %-28s %4zu %4zu %4zu %4zu %5zu %5zu %5zu %5zu %5zu  %zu (%s); %zu\n", st.name.c_str(), st.switches.size(), st.signals.size(),
                    st.sections.size(), st.tracks.size(), c.receptions, c.departures, c.shunting, c.variants, c.variants_dropped, c.most_ways,
                    c.most_ways_route.c_str(), c.walks_dropped);
    }
    std::printf("  total routes %zu\n", total);
    std::printf("\n  stretches:\n");
    for (const auto& st : in.stretches) {
        std::printf("  %-56s", st.name.c_str());
        for (const auto& tr : st.tracks) {
            std::int64_t mm = 0;
            for (const auto s : tr.sections)
                for (const auto e : in.at(s).edges) mm += in.edges[e].length_mm;
            std::printf(" [%s %s %zu blocks %.1f km]", tr.name.c_str(), tr.normal_dir > 0 ? "odd" : "even", tr.sections.size(), static_cast<double>(mm) / 1e6);
        }
        std::printf("\n");
    }
    // What the aspects' rules (rules 7, РУ-56-2018) meet on this route: the exit signals of main tracks
    // (two yellows over a switch's minus) and of side tracks (one light), the departures onto the wrong
    // track with no masts that way (the lunar white) and with them (the ordinary aspects), the entry
    // signals with a block signal before them (the yellow flashing before two yellows).
    std::printf("\n  aspects: %-20s %5s %5s %6s %6s %6s %6s %6s\n", "station", "main", "side", "dep", "wrong", "white", "masts", "pre");
    for (const auto& st : in.stations) {
        std::size_t main_exits = 0, side_exits = 0, departures = 0, wrong = 0, white = 0, masts = 0, pre = 0;
        bool roman = false;
        for (const auto& tr : st.tracks) roman = roman || tr.number.find_first_of("IVX") == 0;
        std::set<sg::SignalId> starts;
        for (const auto id : st.routes) {
            const auto& route = in.at(id);
            if (route.kind != sg::RouteKind::train || route.cls != sg::RouteClass::departure) continue;
            ++departures;
            if (starts.insert(route.start).second) {
                const auto behind = in.at(route.start).behind;
                const bool side = behind != sg::SectionId::none && !in.at(behind).track.empty() && in.at(behind).track.find_first_of("IVX") != 0;
                ++(side ? side_exits : main_exits);
            }
            if (!route.wrong_track || route.stretch == sg::StretchId::none || in.at(route.stretch).tracks.size() < 2) continue;
            ++wrong;
            bool mast = false;
            for (const auto g : in.at(route.stretch).tracks[route.stretch_track].signals)
                mast = mast || (in.at(g).kind == sg::SignalKind::block && in.at(g).dir == route.dir && !in.at(g).als_only);
            ++(mast ? masts : white);
        }
        for (const auto id : st.signals) {
            if (in.at(id).kind != sg::SignalKind::entry) continue;
            for (const auto& g : in.signals)
                if (g.kind == sg::SignalKind::block && !g.als_only && g.next == id) {
                    ++pre;
                    break;
                }
        }
        std::printf("           %-20s %5zu %5zu %6zu %6zu %6zu %6zu %6zu%s\n", st.name.c_str(), main_exits, side_exits, departures, wrong, white, masts, pre,
                    roman ? "" : "  no main track by its number: every exit signal is a side track's");
    }
    std::printf("\n  receptions with three yellows (rules 18): %zu\n", in.three_yellows.size());
    for (const auto& d : in.three_yellows) std::printf("    %s → %s\n", in.at(d.signal).key.c_str(), in.at(d.part).name.c_str());
    const auto timing = time_world(line);
    std::printf("\n  World: a tick %.1f us idle, %.1f us with %zu trains and %zu routes set (of %zu asked)\n", timing.tick_idle_us, timing.tick_busy_us,
                timing.trains, timing.routes_set, timing.routes_asked);
    for (const auto& [why, count] : timing.refusals) std::printf("    refused %zu: %s\n", count, why.c_str());
    std::printf("  snapshot: %zu bytes fresh, %zu bytes with them\n", timing.snapshot_fresh, timing.snapshot_busy);
    for (const auto& n : r.notes) std::printf("  note: %s\n", n.c_str());
}

// The route's speeds, grades and timetable in the trainer (docs/timetables.md, "The trainer"): the
// limits from the speed posts and the grades from the track's heights, the running times counted from
// them, a timetable made from those, and its trains run as trains by the trainer's simulator.
void timetable_on_route(const Loaded& loaded, const std::shared_ptr<const sg::sim::Line>& console, const bool print) {
    namespace sim = sg::sim;
    namespace tt = openrts::timetables;
    sg::RouteProfileReport report;
    auto profile = std::make_shared<sg::LineProfile>(sg::route_profile(*loaded.network, *loaded.line, loaded.route_limit, &report));
    const auto& in = *console->infra;
    check(profile->edges.size() == in.edges.size() && !profile->hash.empty(), "the route's profile has every edge of the graph");
    check(report.posts > 100, "Kuban has its speed posts (" + std::to_string(report.posts) + ")");
    check(report.edges_unbound * 50 < report.edges, "nearly every edge has its place on the route's track (" + std::to_string(report.edges_unbound) + " have none)");
    check(report.most_kmh >= 80 && report.most_kmh <= 200 && report.least_kmh >= 5, "the limits are a railway's: from " + std::to_string(report.least_kmh) +
                                                                                              " to " + std::to_string(report.most_kmh) + " km/h");
    check(report.no_height * 50 < report.edges, "nearly every edge has heights (" + std::to_string(report.no_height) + " have none)");
    check(report.ms < 3000.0, "the profile is read in under 3 s (" + std::to_string(report.ms) + " ms)");
    {
        sg::RouteProfileReport again;
        const auto twice = sg::route_profile(*loaded.network, *loaded.line, loaded.route_limit, &again);
        check(twice.hash == profile->hash, "the profile reads to the same hash each time");
    }
    std::printf("  speeds and grades: %zu posts, the route's limit %d km/h, %zu limit steps from %d to %d km/h, %zu edges unlimited some way, %zu side-track "
                "edges at 40; %zu grade steps, the steepest %.1f per mille, %zu cut at 40, %zu edges without heights, %zu unbound; %.0f ms\n",
                report.posts, report.route_limit_kmh, report.limit_steps, report.least_kmh, report.most_kmh, report.edges_unlimited, report.side_capped,
                report.grade_steps, report.steepest, report.steep, report.no_height, report.edges_unbound, report.ms);

    auto own = std::make_shared<sim::Line>(*console);
    own->route.clear();
    own->scenario = {};
    own->profile = profile;
    for (std::size_t i = 0; i < loaded.line->stations.stations.size() && i < loaded.line->binding.stations.size(); ++i) {
        const auto id = loaded.line->binding.stations[i];
        if (id == sg::StationId::none) continue;
        for (const auto& track : loaded.line->stations.stations[i].tracks)
            if (track.platform) own->stations[ix(id)].platforms.push_back(track.number);
    }
    std::vector<sim::DataIssue> issues;
    auto t0 = std::chrono::steady_clock::now();
    const auto model = sim::line_model(*own, &issues);
    const double model_ms = since(t0);
    own->running = sim::running_of(*own, model);
    check(model.stations.size() == in.stations.size() && model.stretches.size() + 1 == model.stations.size(), "the timetables' line has Kuban's stations and the stretches between");
    std::size_t with_norms = 0;
    for (std::size_t i = 0; i < model.stretches.size(); ++i) {
        const auto& s = model.stretches[i];
        const double km = std::abs(static_cast<double>(model.stations[i + 1].at_mm - model.stations[i].at_mm)) / 1e6;
        const bool has = s.norms[1][0].run_s > 0 || s.norms[1][1].run_s > 0;
        with_norms += has ? 1 : 0;
        if (print)
            std::printf("    %-46s %5.1f km  passenger %4d/%4d s  freight %4d/%4d s (+%d start, +%d stop)  suburban %4d/%4d s\n",
                        (model.stations[i].name + " — " + model.stations[i + 1].name).c_str(), km, s.norms[0][0].run_s, s.norms[0][1].run_s, s.norms[1][0].run_s,
                        s.norms[1][1].run_s, s.norms[1][0].start_s, s.norms[1][0].stop_s, s.norms[2][0].run_s, s.norms[2][1].run_s);
        for (const int way : {0, 1}) {
            const auto run = s.norms[1][static_cast<std::size_t>(way)].run_s;
            if (run <= 0) continue;
            const double kmh = km / (run / 3600.0);
            check(kmh > 20.0 && kmh <= 85.0, model.stations[i].name + " — " + model.stations[i + 1].name + ": a freight train's running time gives " +
                                                 std::to_string(kmh) + " km/h");
        }
    }
    check(with_norms + 2 >= model.stretches.size(), "nearly every stretch has its running times (" + std::to_string(with_norms) + " of " +
                                                         std::to_string(model.stretches.size()) + ")");
    std::size_t serious = 0;
    for (const auto& issue : issues) serious += issue.serious ? 1 : 0;
    std::printf("  the timetables' line: %zu stations, %zu of %zu stretches with running times, counted in %.0f ms; the route's data: %zu remarks, %zu serious\n",
                model.stations.size(), with_norms, model.stretches.size(), model_ms, issues.size(), serious);
    if (print)
        for (const auto& issue : issues) std::printf("    [%s%s] %s\n", sim::area_word(issue.area), issue.serious ? ", !" : "", issue.text.c_str());

    // A timetable made from the running times, and its trains in the trainer.
    tt::GenerateOptions options;
    options.from_s = 8 * 3600;
    options.to_s = 10 * 3600;
    auto timetable = tt::generate(model, options);
    timetable.route = "Kuban_RTS";
    check(timetable.trains.size() >= 6, "a timetable is made for the route (" + std::to_string(timetable.trains.size()) + " trains)");
    std::size_t bad = 0;
    for (const auto& issue : tt::check(timetable, model.station_names()))
        if (issue.kind != tt::Issue::Kind::station_unserved) {
            if (bad++ == 0) check(false, "the made timetable is sound: " + issue.text);
        }
    const auto conflicts = tt::conflicts(timetable, model);
    std::size_t hard = 0;
    for (const auto& c : conflicts) hard += c.kind == tt::Conflict::Kind::opposing || c.kind == tt::Conflict::Kind::too_fast ? 1 : 0;
    if (print)
        for (const auto& c : conflicts) std::printf("    conflict: %s: %s\n", tt::conflict_word(c.kind), c.text.c_str());
    check(hard == 0, "the made timetable has no train faster than its running time and none against another (" + std::to_string(hard) + ")");
    std::vector<std::string> notes;
    const std::int64_t start_s = 8 * 3600 - 600;
    const auto plans = sim::plans_of(*own, model, timetable, start_s, &notes);
    check(plans.size() * 10 >= timetable.trains.size() * 9, "nearly every train of the timetable becomes a plan of the trainer (" + std::to_string(plans.size()) +
                                                                " of " + std::to_string(timetable.trains.size()) + ")");
    for (const auto& note : notes) std::printf("    not run: %s\n", note.c_str());

    sim::Scenario scenario;
    scenario.start_s = static_cast<std::uint32_t>(start_s);
    scenario.dynamics = true;
    scenario.profile = profile->hash;
    scenario.trains = plans;
    const std::shared_ptr<const sim::Line> line = own;
    sim::Simulator simulator(line, scenario);
    check(simulator.dynamics(), "the trainer runs the timetable's trains as trains");
    t0 = std::chrono::steady_clock::now();
    std::map<std::string, std::int32_t> fastest;
    std::map<std::string, std::int64_t> arrived; // number|station: the tick
    std::size_t over_limit = 0, seen = 0, departed_early = 0;
    std::string over;
    const int ticks = 3 * 60 * 60 * sg::ticks_per_second;
    for (int i = 0; i < ticks; ++i) {
        const auto& out = simulator.step();
        for (const auto& e : out.graph) {
            if (e.station == sg::StationId::none) continue;
            if (e.kind == sg::GraphEvent::Kind::arrived || e.kind == sg::GraphEvent::Kind::passed) arrived.try_emplace(e.number + "|" + in.at(e.station).name, e.tick);
            if (e.kind == sg::GraphEvent::Kind::departed) {
                // Not before its timetable's time.
                for (const auto& plan : plans)
                    if (plan.number == e.number)
                        for (const auto& stop : plan.stops)
                            if (stop.station == in.at(e.station).name && stop.depart_s > 0 && e.tick < static_cast<sg::Tick>(stop.depart_s) * sg::ticks_per_second) ++departed_early;
            }
        }
        if (i % 10 != 0) continue;
        for (const auto& t : simulator.trains()) {
            if (!t.loco) continue;
            ++seen;
            fastest[t.number] = std::max(fastest[t.number], t.speed_mm_s);
            const auto under = simulator.under(t);
            if (under.limit_mm_s > 0 && t.speed_mm_s > under.limit_mm_s + 300) {
                if (over_limit++ < 12 && print)
                    std::printf("    over: tick %d %s at %d mm/s under %d in %s head %d edges %zu\n", i, t.number.c_str(), t.speed_mm_s, under.limit_mm_s,
                                in.at(in.edges[t.edges.front()].section).key.c_str(), t.head_mm, t.edges.size());
                if (over.empty()) over = t.number + " at " + std::to_string(t.speed_mm_s) + " mm/s under " + std::to_string(under.limit_mm_s);
            }
        }
    }
    const double run_ms = since(t0);
    if (print) {
        for (const auto& plan : plans) {
            std::printf("    plan %s kind %d dir %+d at %u s where «%s» length %d m:", plan.number.c_str(), plan.kind, plan.dir, plan.at_s, plan.where.c_str(), plan.length_m);
            for (const auto& stop : plan.stops)
                std::printf(" %s[%s%d..%d dwell %u%s]", stop.station.c_str(), stop.pass ? "pass " : "", stop.arrive_s, stop.depart_s, stop.dwell_s, stop.end ? " end" : "");
            std::printf("\n");
        }
        for (const auto& t : simulator.trains())
            std::printf("    at the end: %s in %s at %d mm/s%s%s%s\n", t.number.c_str(), in.at(in.edges[t.edges.front()].section).key.c_str(), t.speed_mm_s,
                        t.held ? " held" : "", t.dwelling ? " dwelling" : "", t.stood ? " stood" : "");
        for (const auto& [key, tick] : arrived) std::printf("    %s at %lld s\n", key.c_str(), static_cast<long long>(tick / sg::ticks_per_second));
        // Why a train that stands does not go: the departures from the signal before it.
        for (const auto& t : simulator.trains()) {
            if (t.speed_mm_s != 0 || t.dwelling) continue;
            const auto sig = in.signal_at(in.far_node(t.edges.front(), t.dir), t.dir);
            if (sig == sg::SignalId::none) {
                std::printf("    %s: no signal before it\n", t.number.c_str());
                continue;
            }
            std::printf("    %s stands before %s (kind %d, aspect %d, lenses %s, wrong %d, ahead %s, behind %s, head %d of %d, edges %zu):\n", t.number.c_str(),
                        in.at(sig).name.c_str(), static_cast<int>(in.at(sig).kind), static_cast<int>(simulator.world().state().signals[ix(sig)].shown),
                        in.at(sig).lenses.c_str(), in.at(sig).wrong_track ? 1 : 0, in.at(sig).ahead == sg::SectionId::none ? "-" : in.at(in.at(sig).ahead).key.c_str(),
                        in.at(sig).behind == sg::SectionId::none ? "-" : in.at(in.at(sig).behind).key.c_str(), t.head_mm, in.edges[t.edges.front()].length_mm,
                        t.edges.size());
            for (const auto& r : in.routes)
                if (r.kind == sg::RouteKind::train && r.next_signal == sig) std::printf("      comes by %s\n", r.key.c_str());
            for (const auto& r : in.routes) {
                if (r.start != sig || r.kind != sg::RouteKind::train) continue;
                sg::SetRoute request;
                request.start = r.start;
                request.kind = r.kind;
                request.end.section = r.cls == sg::RouteClass::departure ? r.beyond : r.destination;
                const auto preview = simulator.world().preview(request);
                std::printf("      %s%s%s: %s\n", r.name.c_str(), r.wrong_track ? " (wrong track)" : "", r.diverging ? " (diverging)" : "",
                            sg::describe(preview.reasons, in, &simulator.world().state()).c_str());
            }
        }
    }
    check(over_limit == 0, "no train runs over the limit in force over its length: " + over);
    check(departed_early == 0, "no train leaves a stop before its timetable's time (" + std::to_string(departed_early) + ")");
    check(seen > 0 && !fastest.empty(), "the timetable's trains run on the route");
    // How they kept the timetable: the first hour's arrivals against the plan.
    std::size_t compared = 0, late3 = 0, early = 0;
    std::int64_t worst = 0;
    std::string worst_at;
    for (const auto& plan : plans)
        for (const auto& stop : plan.stops) {
            const auto at = arrived.find(plan.number + "|" + stop.station);
            const std::int32_t planned = stop.pass ? stop.depart_s : stop.arrive_s;
            if (at == arrived.end() || planned < 0) continue;
            const std::int64_t late = static_cast<std::int64_t>(at->second / sg::ticks_per_second) - planned;
            ++compared;
            late3 += late > 180 ? 1 : 0;
            early += late < -180 ? 1 : 0;
            if (std::abs(late) > std::abs(worst)) {
                worst = late;
                worst_at = plan.number + " at " + stop.station;
            }
        }
    std::string top;
    for (const auto& [number, v] : fastest) top += " " + number + ":" + std::to_string(v * 9 / 2500);
    std::printf("  the timetable in the trainer: %zu trains made, %zu plans; three hours (%d ticks) in %.0f ms; %zu arrivals and passes compared with the plan: "
                "%zu over 3 min late, %zu over 3 min early, the worst %+lld s (%s); the greatest speeds, km/h:%s\n",
                timetable.trains.size(), plans.size(), ticks, run_ms, compared, late3, early, static_cast<long long>(worst), worst_at.c_str(), top.c_str());
    check(compared >= 60, "the trains reach the stations of their timetable (" + std::to_string(compared) + " arrivals and passes in three hours)");
    check(late3 * 10 <= compared, "nine arrivals of ten are within three minutes of the timetable (" + std::to_string(late3) + " of " + std::to_string(compared) + " are later)");
    check(run_ms < 60000.0, "three hours of the route's timetable run in under a minute (" + std::to_string(run_ms) + " ms)");
    // The state with the trains' dynamics goes through a snapshot whole.
    std::string error;
    const auto copy = sim::Simulator::restore(line, simulator.snapshot(), error);
    check(copy != nullptr && copy->hash() == simulator.hash(), "a snapshot of the route's session restores to the same state: " + error);
    // Another profile is not this recording's.
    auto other = std::make_shared<sim::Line>(*own);
    other->profile.reset();
    const auto refused = sim::Simulator::restore(other, simulator.snapshot(), error);
    check(refused == nullptr && !error.empty(), "a snapshot made with the route's speeds is refused on a line without them");
}

void block_posts(const std::filesystem::path& root);
void no_stretch_to_itself(const std::filesystem::path& root);

// Compound routes on a real station (chain.hpp): every far end of every train signal is found, by a way that
// holds together, and is set by one command and taken off by one cancel.
void compound_on_route(const sg::RouteLine& line, const std::string& name) {
    const auto& in = *line.infra;
    const auto station = in.station(name);
    if (station == sg::StationId::none) return;
    // What one route after another leads to, walked plainly: the search must find the same ends.
    const auto walked = [&](const sg::SignalId start) {
        std::set<sg::RouteId> last;
        sg::RouteChain chain;
        std::size_t steps = 0;
        const std::function<void(sg::SignalId)> go = [&](const sg::SignalId from) {
            if (++steps > 200000) return;
            for (const auto id : in.routes_from(from)) {
                const auto& r = in.at(id);
                if (r.kind != sg::RouteKind::train) continue;
                chain.push_back(id);
                const bool holds = chain.size() == 1 || sg::is_chain(in, chain, start, sg::SignalId::none, r.sections.back());
                if (holds && chain.size() > 1) last.insert(id);
                if (holds && chain.size() < sg::chain_limit && r.track_end && r.next_signal != sg::SignalId::none && in.at(r.next_signal).station == station)
                    go(r.next_signal);
                chain.pop_back();
            }
        };
        go(start);
        check(steps <= 200000, name + ": the plain walk from " + in.at(start).name + " comes to its end");
        return last;
    };
    sg::World world(line.infra, sg::game_settings(), 1);
    for (std::size_t i = 0; i < in.stations.size(); ++i) world.set_control(static_cast<sg::StationId>(i), sg::Control::dsp, 1);
    world.set_compound(station, true);
    sg::Field field;
    sg::TickOutput out;
    world.tick(field, out);
    std::uint64_t command_id = 1;
    const auto give = [&](sg::CommandBody body) {
        sg::Command c;
        c.id = command_id++;
        c.actor = sg::Actor{1, 1, sg::Role::dsp};
        c.body = std::move(body);
        world.submit(std::move(c));
        world.tick(field, out);
        return out.replies.empty() ? sg::Reply{} : out.replies.front();
    };
    struct Pairs {
        std::size_t all = 0, set = 0, direction = 0;
    };
    Pairs tracks, departures;
    std::size_t starts = 0, most_ways = 0, longest = 0;
    double worst_find = 0.0, worst_far = 0.0, worst_preview = 0.0, worst_buttons = 0.0;
    std::size_t far_buttons = 0;
    std::map<std::string, std::size_t> refusals;
    for (const auto start : in.at(station).signals) {
        auto t0 = std::chrono::steady_clock::now();
        const auto far = sg::far_routes(in, start);
        worst_far = std::max(worst_far, since(t0));
        const auto plain = walked(start);
        check(std::set<sg::RouteId>(far.begin(), far.end()) == plain,
              name + ": the far ends from " + in.at(start).name + ": " + std::to_string(far.size()) + ", walked " + std::to_string(plain.size()));
        if (far.empty()) continue;
        ++starts;
        // The buttons a console lights past the first signal: each on a way there is.
        t0 = std::chrono::steady_clock::now();
        const auto buttons = sg::far_variants(in, start, {});
        worst_buttons = std::max(worst_buttons, since(t0));
        far_buttons += buttons.size();
        for (const auto b : buttons) {
            const std::vector<sg::VariantId> one{b};
            for (const auto id : sg::far_routes(in, start, one)) {
                const auto& r = in.at(id);
                const auto way = sg::find_chains(in, start, sg::SignalId::none, r.destination != sg::SectionId::none ? r.destination : r.beyond, 1, {}, one);
                check(!way.empty() && std::any_of(way.front().begin(), way.front().end(), [&](const sg::RouteId p) { return sg::runs_over(in.at(p), one); }),
                      name + ": the way from " + in.at(start).name + " over " + in.variants[ix(b)].name + " to " + r.name + " runs over the button");
            }
        }
        std::set<std::pair<sg::SignalId, sg::SectionId>> ends;
        for (const auto id : far) {
            const auto& r = in.at(id);
            // The end as a console clicks it: the track, or the first block of the stretch.
            const auto section = r.destination != sg::SectionId::none ? r.destination : r.beyond;
            if (section == sg::SectionId::none || !ends.insert({sg::SignalId::none, section}).second) continue;
            // An end one route leads to as well is set by it, as before.
            if (in.find_route(start, sg::SignalId::none, section, sg::RouteKind::train)) continue;
            auto& pairs = r.cls == sg::RouteClass::departure ? departures : tracks;
            ++pairs.all;
            t0 = std::chrono::steady_clock::now();
            const auto ways = sg::find_chains(in, start, sg::SignalId::none, section);
            worst_find = std::max(worst_find, since(t0));
            most_ways = std::max(most_ways, ways.size());
            const std::string what = in.at(start).name + " → " + in.at(section).name;
            check(!ways.empty(), name + ": " + what + " has a way");
            for (const auto& way : ways) {
                check(sg::is_chain(in, way, start, sg::SignalId::none, section), name + ": a way of " + what + " holds together");
                longest = std::max(longest, way.size());
            }
            sg::SetRoute ask{start, sg::RouteEnd{sg::SignalId::none, section}, sg::RouteKind::train, true, false};
            ask.compound = true;
            t0 = std::chrono::steady_clock::now();
            const auto preview = world.preview(ask);
            worst_preview = std::max(worst_preview, since(t0));
            if (!preview.reasons.empty()) {
                // The station is empty: only a stretch running the other way stands against a departure.
                const bool direction = std::all_of(preview.reasons.begin(), preview.reasons.end(), [](const sg::Reason& why) { return why.code == sg::ReasonCode::stretch_direction; });
                if (direction) ++pairs.direction;
                else ++refusals[sg::describe(preview.reasons, in, &world.state())];
                continue;
            }
            ask.chain = preview.chain;
            const auto reply = give(ask);
            const auto ids = world.state().chain(reply.instance);
            check(reply.outcome == sg::Outcome::done && ids.size() == preview.chain.size(), name + ": " + what + " is set whole: " + sg::describe(reply.reasons, in, &world.state()));
            sg::Aspect first = sg::Aspect::red;
            for (int i = 0; i < 40; ++i) {
                world.tick(field, out);
                const auto shown = world.state().signals[ix(start)].shown;
                if (first == sg::Aspect::red) first = shown;
            }
            bool open = true;
            for (const auto id : ids) open = open && world.state().instance(id) && world.state().instance(id)->signal_open;
            check(open && first != sg::Aspect::red && first == world.state().signals[ix(start)].shown, name + ": " + what + ": its signals are open, the first aspect of the start is the right one");
            (void)give(sg::CancelRoute{reply.instance});
            for (int i = 0; i < 45; ++i) world.tick(field, out);
            check(world.state().routes.empty(), name + ": " + what + " is taken off by one cancel");
            if (open) ++pairs.set;
        }
    }
    // A section of the best way occupied: the interlocking takes the best of the ways round it, however many
    // ways there are, and refuses only where there is none.
    std::size_t round = 0, shut = 0, whole_ways = 0;
    double worst_round = 0.0;
    for (const auto start : in.at(station).signals) {
        for (const auto id : sg::far_routes(in, start)) {
            const auto section = in.at(id).destination;
            if (section == sg::SectionId::none || in.find_route(start, sg::SignalId::none, section, sg::RouteKind::train)) continue;
            const auto ways = sg::find_chains(in, start, sg::SignalId::none, section, 1000000);
            whole_ways = std::max(whole_ways, ways.size());
            if (ways.empty()) continue;
            // The track between the first route and the second.
            const auto taken = in.at(ways.front().front()).sections.back();
            sg::TrainExtent stands;
            for (std::size_t e = 0; e < in.edges.size(); ++e)
                if (in.edges[e].section == taken) stands.edges.push_back(static_cast<std::uint32_t>(e));
            field.extents = {stands};
            world.tick(field, out);
            check(world.state().sections[ix(taken)].occupancy == sg::Occupancy::occupied, name + ": " + in.at(taken).name + " is occupied");
            const auto free = std::find_if(ways.begin(), ways.end(), [&](const sg::RouteChain& way) {
                return std::none_of(way.begin(), way.end(), [&](const sg::RouteId piece) {
                    const auto& s = in.at(piece).sections;
                    return std::find(s.begin(), s.end(), taken) != s.end();
                });
            });
            sg::SetRoute ask{start, sg::RouteEnd{sg::SignalId::none, section}, sg::RouteKind::train, true, false};
            ask.compound = true;
            const auto t0 = std::chrono::steady_clock::now();
            const auto preview = world.preview(ask);
            worst_round = std::max(worst_round, since(t0));
            const std::string what = name + ": " + in.at(start).name + " → " + in.at(section).name + ", " + in.at(taken).name + " occupied: ";
            if (free != ways.end()) check(preview.reasons.empty() && preview.chain == *free, what + "the best way round it");
            else check(!preview.reasons.empty() && preview.chain == ways.front(), what + "no way");
            ++(free != ways.end() ? round : shut);
        }
    }
    field.extents.clear();
    world.tick(field, out);
    std::printf("  %s, the first track of the best way occupied: %zu ends by another way, %zu by none; up to %zu ways to an end; a preview in %.2f ms at most\n",
                name.c_str(), round, shut, whole_ways, worst_round);
    std::printf("  %s, compound routes: %zu start signals; far tracks %zu (set and cancelled %zu), far stretches %zu (set %zu, the stretch runs the other way %zu); "
                "up to %zu ways to an end, up to %zu routes in one; the far ends in %.2f ms, the ways in %.2f ms, a preview in %.2f ms at most\n",
                name.c_str(), starts, tracks.all, tracks.set, departures.all, departures.set, departures.direction, most_ways, longest, worst_far, worst_find, worst_preview);
    std::printf("  %s, the variant buttons past the first signal: %zu over the start signals, a signal's in %.2f ms at most\n", name.c_str(), far_buttons, worst_buttons);
    for (const auto& [why, count] : refusals) std::printf("    %zu: %s\n", count, why.c_str());
    check(tracks.all > 0 && tracks.set == tracks.all, name + ": every far track is set on an empty station");
}

// Krasnodar-1 in the World (rules 18): its parts Б up to the dividing signals with three yellows, over a
// switch's minus and straight, its whole tracks with two.
void three_yellows_shown(const sg::RouteLine& line) {
    const auto& in = *line.infra;
    const auto station = in.station("Краснодар-1");
    const auto from = in.signal("Краснодар-1:ЧМI");
    check(station != sg::StationId::none && from != sg::SignalId::none, "Краснодар-1 has its ЧМI");
    if (station == sg::StationId::none || from == sg::SignalId::none) return;
    for (const auto& [to, wanted] : {std::pair{"4БП", sg::Aspect::three_yellow}, std::pair{"3БП", sg::Aspect::three_yellow}, std::pair{"18П", sg::Aspect::two_yellow}}) {
        sg::World world(line.infra, sg::game_settings(), 1);
        world.set_control(station, sg::Control::dsp, 1);
        sg::Field field;
        sg::TickOutput out;
        world.tick(field, out);
        sg::Command command;
        command.id = 1;
        command.actor = sg::Actor{1, 1, sg::Role::dsp};
        command.body = sg::SetRoute{from, sg::RouteEnd{sg::SignalId::none, in.section(std::string("Краснодар-1:") + to)}, sg::RouteKind::train, true, false};
        world.submit(command);
        for (int i = 0; i < 1200 && world.state().signals[ix(from)].shown == sg::Aspect::red; ++i) world.tick(field, out);
        check(world.state().signals[ix(from)].shown == wanted, std::string("Краснодар-1: ЧМI → ") + to + (wanted == sg::Aspect::three_yellow ? ": three yellows" : ": two yellows"));
    }
}

// A station's own signals the route's files leave on automatic block (UnitFlags 4) are its route and
// exit signals, not a stretch's: Околицы's on its main tracks, with the routes from them and no route
// that runs past them (testers 2026-12-27: none on 2А, 2БВ on the console). The repeaters stay out.
void automatic_station_signals(const sg::Infrastructure& in) {
    const auto kind = [&](const char* name) {
        const auto s = in.signal(std::string("Околицы:") + name);
        return s == sg::SignalId::none ? std::optional<sg::SignalKind>{} : std::optional(in.at(s).kind);
    };
    for (const char* name : {"НМ1", "НМ1Б", "НМ1В", "ЧМ2А", "ЧМ2Б", "ЧМ2В"})
        check(kind(name) == sg::SignalKind::route, std::string("Околицы: ") + name + " is a route signal");
    check(kind("Н1А") == sg::SignalKind::exit, "Околицы: Н1А is an exit signal");
    check(!kind("ПНМ30") && !kind("ПНМ32"), "Околицы: the repeaters end no route");
    for (const char* key : {"Ч-2АП", "ЧМ2А-2БВП(2)", "ЧМ2Б-2БВП", "ЧМ2В-IIП", "Н-IП", "НМ1-1БВП", "НМ1Б-1АП", "Н1А-Немцово"})
        check(has_route(in, std::string("Околицы:") + key), std::string("Околицы: ") + key + " is a route");
    for (const char* key : {"Ч-IIП", "Н-2БВП", "НМ2-Немцово"})
        check(!has_route(in, std::string("Околицы:") + key), std::string("Околицы: ") + key + " would run past a signal of the station");
}

// The receptions with three yellows on the installed routes: Krasnodar-1's onto the parts Б by its ЧМI and ЧМII,
// Павловск-I's onto its parts by НМ1Г, НМ2Г, ЧМ1А and ЧМ2А. None where the database marks none (Новокузнецк-Пассажирский's
// divided tracks 6 and 9, Krasnodar-1's parts А from НМI and НМII) or where a mark has no such route.
void three_yellows_on_route(const std::string& route, const sg::Infrastructure& in) {
    std::set<std::string> found, wanted;
    std::string text;
    for (const auto& d : in.three_yellows) found.insert(in.at(d.signal).key + " → " + in.at(d.part).name);
    for (const auto& f : found) text += " [" + f + "]";
    std::printf("  %s: %zu receptions with three yellows%s\n", route.c_str(), found.size(), text.c_str());
    if (route == "Kuban_RTS") {
        for (const char* from : {"ЧМI", "ЧМII"})
            for (const char* part : {"1БП", "2БП", "3БП", "4БП", "5БП", "6БП"}) wanted.insert(std::string("Краснодар-1:") + from + " → " + part);
    } else if (route == "Pavlovsk_RTS") {
        for (const char* from : {"НМ1Г", "НМ2Г"})
            for (const char* part : {"7БП", "8БП", "9БП", "10БП"}) wanted.insert(std::string("Павловск-I:") + from + " → " + part);
        for (const char* from : {"ЧМ1А", "ЧМ2А"})
            for (const char* part : {"7АП", "8АП", "9АП", "10АП"}) wanted.insert(std::string("Павловск-I:") + from + " → " + part);
    } else if (route != "Novokuznetsk" && route != "Uspensk_RTS") {
        return;
    }
    check(found == wanted, route + ": the receptions with three yellows, " + std::to_string(wanted.size()) + " wanted, found:" + text);
}

// The wire on the consoles' diagrams (Кубань's .electrodb): the depot and the yards with none are hatched,
// the main tracks are not.
void wire_on_consoles(const sg::RouteLine& line, const sg::sim::Line& console) {
    check(line.wire.cover == diagram::WireCover::parts && !line.wire.bare.empty(), "Kuban has its wire by parts");
    std::size_t runs = 0, off = 0, mains = 0, mains_bare = 0;
    std::string where;
    for (const auto& view : console.stations) {
        check(view.layout.wire == diagram::WireCover::parts, view.name + ": the console knows of the wire");
        runs += view.layout.bare.size();
        // Every hatched line lies on a drawn piece.
        const auto on = [](const diagram::Point p, const diagram::TrackPiece& t) {
            const double dx = t.b.x - t.a.x, dy = t.b.y - t.a.y, l2 = dx * dx + dy * dy;
            const double at = l2 > 0.0 ? std::clamp(((p.x - t.a.x) * dx + (p.y - t.a.y) * dy) / l2, 0.0, 1.0) : 0.0;
            return std::hypot(t.a.x + dx * at - p.x, t.a.y + dy * at - p.y) < 0.02;
        };
        for (const auto& b : view.layout.bare) {
            const diagram::Point middle{(b.a.x + b.b.x) / 2, (b.a.y + b.b.y) / 2};
            if (std::none_of(view.layout.tracks.begin(), view.layout.tracks.end(), [&](const diagram::TrackPiece& t) { return on(middle, t); })) ++off;
        }
        for (const auto& t : view.layout.tracks) {
            if (t.section != "IП" && t.section != "IIП") continue;
            ++mains;
            const diagram::Point middle{(t.a.x + t.b.x) / 2, (t.a.y + t.b.y) / 2};
            for (const auto& b : view.layout.bare)
                if (on(middle, {.a = b.a, .b = b.b})) {
                    ++mains_bare;
                    where += " " + view.name + ":" + t.section;
                    break;
                }
        }
    }
    std::printf("  the wire: %zu track nodes with a part of no wire, %zu hatched lines on the diagrams; %zu pieces of the main tracks, %zu of them hatched\n",
                line.wire.bare.size(), runs, mains, mains_bare);
    check(runs > 50, "the tracks with no wire are on the diagrams (" + std::to_string(runs) + ")");
    check(off == 0, "every hatched line lies on a track (" + std::to_string(off) + " do not)");
    check(mains > 20 && mains_bare == 0, "no main track is hatched (" + std::to_string(mains_bare) + " of " + std::to_string(mains) + ":" + where + ")");
}

void content(const std::filesystem::path& root) {
    const auto loaded = load(root, "Kuban_RTS");
    check(loaded.line != nullptr, "Kuban builds: " + loaded.error);
    if (!loaded.line) return;
    const auto& line = *loaded.line;
    const auto& in = *line.infra;
    const auto& r = line.report;
    check(in.stations.size() == 14, "Kuban has 14 stations (" + std::to_string(in.stations.size()) + ")");
    check(r.slot_errors == 0, "no point with more than two ways one way (" + std::to_string(r.slot_errors) + ")");
    check(line.build_ms < 3000.0, "the infrastructure and its routes build in under 3 s (" + std::to_string(line.build_ms) + " ms)");
    for (std::size_t i = 0; i < in.stations.size(); ++i) {
        const auto& st = in.stations[i];
        const auto& c = r.search.stations[i];
        check(c.receptions > 0, st.name + " has receptions");
        check(c.departures > 0, st.name + " has departures");
        check(!st.tracks.empty(), st.name + " has tracks with sections");
        check(st.left != sg::StretchId::none || st.right != sg::StretchId::none, st.name + " has a stretch");
    }
    for (std::size_t e = 0; e < in.edges.size(); ++e) check(in.edges[e].section != sg::SectionId::none, "an edge with no section");
    for (const auto& st : in.stations)
        for (const auto& tr : st.tracks) check(in.at(tr.section).kind != sg::SectionKind::block, st.name + ": track " + tr.number + " is a station's section");
    variant_buttons(in, "Kuban");
    // Rules 5 on the real stations: a shunting route toward a stretch ends behind a shunting signal.
    for (const auto& route : in.routes)
        if (route.behind_signal)
            check(route.end_signal != sg::SignalId::none && in.at(route.end_signal).kind != sg::SignalKind::entry, route.key + " ends behind a shunting signal");
    const auto k1 = in.station("Краснодар-1");
    check(k1 != sg::StationId::none, "Краснодар-1 is a station of the line");
    if (k1 != sg::StationId::none) {
        check(in.at(k1).switches.size() >= 140, "Краснодар-1 has its switches (" + std::to_string(in.at(k1).switches.size()) + ")");
        const auto buttons = std::count_if(in.variants.begin(), in.variants.end(), [&](const sg::VariantPoint& v) { return v.station == k1; });
        check(buttons >= 5 && buttons <= 30, "Краснодар-1 has a few variant buttons (" + std::to_string(buttons) + ")");
        check(in.at(k1).routes.size() < 6000, "Краснодар-1's table stays within 6000 routes (" + std::to_string(in.at(k1).routes.size()) + ")");
    }
    compound_on_route(line, "Краснодар-1");
    three_yellows_shown(line);
    const auto timing = time_world(line);
    check(timing.tick_busy_us < 2000.0, "a tick of the World takes under 2 ms (" + std::to_string(timing.tick_busy_us) + " us)");
    check(timing.routes_set > 0, "receptions lock on the real stations (" + std::to_string(timing.routes_set) + " of " + std::to_string(timing.routes_asked) + ")");
    check(timing.snapshot_busy < 400000, "the snapshot stays small (" + std::to_string(timing.snapshot_busy) + " bytes)");
    const auto again = load(root, "Kuban_RTS");
    check(again.line && again.line->infra->hash == in.hash, "Kuban builds to the same hash each time");
    // The line as the consoles take it.
    const sg::RouteBuildOptions options;
    same_graph(in, options.search, "Kuban");
    auto t0 = std::chrono::steady_clock::now();
    auto files = sg::console_files(line, "Kuban_RTS", "kuban_rts", options.search);
    const double files_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::size_t bytes = 0;
    for (const auto& [name, text] : files.texts) bytes += text.size();
    sg::sim::LineFiles line_files;
    line_files.main = files.main;
    line_files.texts = files.texts;
    t0 = std::chrono::steady_clock::now();
    const auto console = sg::sim::load_line(line_files);
    const double read_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    check(console.ok(), "the consoles' line reads from its texts: " + console.error);
    std::printf("  the consoles' line: %zu texts, %.0f kB, written in %.0f ms, read in %.0f ms; pieces %zu (cut %zu, off the graph %zu), signals %zu "
                "(not drawn %zu), switches %zu (unbound %zu), stations without a diagram %zu\n",
                files.texts.size(), static_cast<double>(bytes) / 1000.0, files_ms, read_ms, files.pieces, files.pieces_cut, files.pieces_unbound,
                files.signals, files.signals_dropped, files.switches, files.switches_unbound, files.stations_without);
    if (console.ok()) {
        const auto& cl = *console.line;
        check(cl.infra->hash == in.hash, "the consoles' line has the server's graph");
        check(cl.route == "kuban_rts" && cl.stations.size() == in.stations.size(), "it names its route and every station");
        wire_on_consoles(line, cl);
        check(files_ms + read_ms < 2000.0, "the consoles' line is written and read in under 2 s");
        trainer_on_route(console.line);
        timetable_on_route(loaded, console.line, std::getenv("OPENRTS_ROUTE_TIMES") != nullptr);
        std::size_t pieces = 0, unknown = 0, signals = 0, unknown_signals = 0, switches = 0, unknown_switches = 0, lit = 0;
        std::set<sg::SectionId> drawn;
        for (std::size_t i = 0; i < cl.stations.size(); ++i) {
            const auto& view = cl.stations[i];
            check(view.name == in.stations[i].name, "station " + std::to_string(i) + " keeps its name");
            for (const auto& t : view.layout.tracks) {
                ++pieces;
                const auto id = in.section(view.name + ":" + t.section);
                if (id == sg::SectionId::none) ++unknown;
                else drawn.insert(id);
            }
            for (const auto& s : view.layout.signals) {
                ++signals;
                if (in.signal(view.name + ":" + s.name) == sg::SignalId::none) ++unknown_signals;
            }
            for (const auto& w : view.layout.switches) {
                ++switches;
                if (in.sw(view.name + ":" + w.number) == sg::SwitchId::none) ++unknown_switches;
            }
        }
        // The routes' bands: each edge of a station's route has its place on that station's diagram, and the
        // places of a route's edges join into one line.
        {
            std::size_t edges = 0, placed = 0, table = 0, whole = 0, joined = 0, shapes = 0;
            for (const auto& view : cl.stations) shapes += view.shapes.size();
            for (const auto& r : in.routes) {
                if (r.beyond_entry) continue;
                ++table;
                const auto& places = cl.stations[ix(r.station)].shapes;
                bool all = true, one = true;
                const diagram::Point* last = nullptr;
                for (const auto e : r.path) {
                    if (in.at(in.edges[e].section).station != r.station) continue;
                    ++edges;
                    const auto it = places.find(e);
                    if (it == places.end() || it->second.size() < 2) {
                        all = false;
                        continue;
                    }
                    ++placed;
                    const auto& first = r.dir > 0 ? it->second.front() : it->second.back();
                    if (last && (std::abs(last->x - first.x) > 0.05f || std::abs(last->y - first.y) > 0.05f)) one = false;
                    last = r.dir > 0 ? &it->second.back() : &it->second.front();
                }
                if (all) ++whole;
                if (all && one) ++joined;
            }
            for (const auto& v : in.variants) {
                const auto& places = cl.stations[ix(v.station)].shapes;
                const auto it = places.find(v.edge);
                check(it != places.end() && it->second.size() >= 2, "button " + v.name + " of " + in.at(v.station).name + " has its place on the diagram");
            }
            std::printf("  the routes' bands: %zu edges placed on the diagrams; of the routes' %zu station edges %zu have a place; %zu of %zu routes "
                        "are drawn whole, %zu of them in one line\n",
                        shapes, edges, placed, whole, table, joined);
            check(placed * 100 >= edges * 97, "nearly every edge of a route has its place on the diagram");
            check(whole * 100 >= table * 90, "nine routes of ten are drawn whole");
            check(joined * 100 >= whole * 90, "and their edges join into one line");
            std::size_t out = 0;
            std::set<sg::SignalId> entries;
            for (const auto& r : in.routes)
                if (r.beyond_entry) {
                    ++out;
                    entries.insert(r.end_signal);
                }
            std::printf("  ways out past an entry signal («Выезд за входной»): %zu, past %zu entry signals\n", out, entries.size());
            // What stands behind the entry signals of this route, for the count above.
            std::size_t all = 0, track = 0, switches = 0, block = 0, with_shunt = 0;
            for (const auto& sgn : in.signals) {
                if (sgn.kind != sg::SignalKind::entry) continue;
                ++all;
                if (sgn.ahead == sg::SectionId::none) continue;
                const auto kind = in.at(sgn.ahead).kind;
                if (kind == sg::SectionKind::track) ++track;
                else if (kind == sg::SectionKind::switch_area) ++switches;
                else ++block;
                bool back = false;
                for (const auto& r : in.routes) back = back || (r.behind_signal && r.destination == sgn.ahead);
                if (back) ++with_shunt;
                else std::printf("    no shunting signal behind %s of %s (section %s)\n", sgn.name.c_str(), in.at(sgn.station).name.c_str(), in.at(sgn.ahead).name.c_str());
            }
            std::printf("  entry signals: %zu; behind them a track %zu (a shunting signal brings a move back at %zu), a switch section %zu, "
                        "a block section %zu\n",
                        all, track, with_shunt, switches, block);
            check(out + in.table_routes() == in.routes.size(), "the ways out stand after the table's routes");
        }
        std::size_t station_sections = 0;
        for (std::size_t i = 0; i < in.sections.size(); ++i)
            if (in.sections[i].station != sg::StationId::none) {
                ++station_sections;
                if (drawn.contains(static_cast<sg::SectionId>(i))) ++lit;
            }
        std::printf("  on the diagrams: %zu pieces (%zu of no section), %zu signals (%zu unknown), %zu switches (%zu unknown); %zu of %zu station "
                    "sections are drawn\n",
                    pieces, unknown, signals, unknown_signals, switches, unknown_switches, lit, station_sections);
        check(pieces > 1000 && unknown * 20 < pieces, "nearly every drawn piece is a section of the interlocking (" + std::to_string(unknown) + " of " + std::to_string(pieces) + " are not)");
        check(unknown_signals == 0, "every drawn signal is the interlocking's (" + std::to_string(unknown_signals) + " are not)");
        check(unknown_switches * 20 < switches + 1, "nearly every drawn switch is the interlocking's (" + std::to_string(unknown_switches) + " of " + std::to_string(switches) + " are not)");
        check(lit * 10 >= station_sections * 9, "nine station sections of ten are on a diagram (" + std::to_string(lit) + " of " + std::to_string(station_sections) + ")");
    }
    block_posts(root);
    no_stretch_to_itself(root);
}

// The block posts (2026-12-20, docs "Block posts"): Uspensk's «Путевой пост N км» platforms, each a
// place with its switch and its own signals; a post splits its stretch in two (Усть-Богородск — пост
// 1009 км on two tracks, I and II, пост 1009 км — Красная Горка on one); no stretch runs from a
// station back to itself.
void block_posts(const std::filesystem::path& root) {
    const auto loaded = load(root, "Uspensk_RTS");
    if (!loaded.line) {
        std::printf("  Uspensk_RTS: not built (%s), its block posts not checked\n", loaded.error.c_str());
        return;
    }
    const auto& in = *loaded.line->infra;
    std::size_t posts = 0;
    for (const auto& st : in.stations) {
        if (st.name.rfind("Путевой пост ", 0) != 0) continue;
        ++posts;
        std::size_t train = 0;
        for (const auto s : st.signals)
            if (in.at(s).kind != sg::SignalKind::shunt) ++train;
        check(st.switches.size() == 1 && train >= 3, st.name + ": its switch and its signals (" + std::to_string(st.switches.size()) + ", " + std::to_string(train) + ")");
        check(st.left != sg::StretchId::none && st.right != sg::StretchId::none, st.name + " splits its stretch");
    }
    std::printf("  Uspensk: %zu block posts of %zu places\n", posts, in.stations.size());
    check(posts == 6, "Uspensk has its six block posts (" + std::to_string(posts) + ")");
    for (const auto& stretch : in.stretches) {
        check(stretch.a == sg::StationId::none || stretch.a != stretch.b, stretch.name + ": a stretch from a station back to itself");
        std::set<std::string> names;
        for (const auto& tr : stretch.tracks) names.insert(tr.name);
        if (stretch.tracks.size() == 2) check(names.contains("I") && names.contains("II"), stretch.name + ": two tracks, I and II");
    }
    const auto find = [&](const std::string& name) {
        for (const auto& st : in.stretches)
            if (st.name == name) return &st;
        return static_cast<const sg::Stretch*>(nullptr);
    };
    const auto* two = find("Усть-Богородск — Путевой пост 1009 км");
    const auto* one = find("Путевой пост 1009 км — Красная Горка");
    check(two && two->tracks.size() == 2, "Усть-Богородск — пост 1009 км: two tracks");
    check(one && one->tracks.size() == 1, "пост 1009 км — Красная Горка: one track");
}

// A route's parks under their station's name (docs "Parks under a station's name"): on Chernyshevsk
// «Нижневолжск (Порт)», «Нижневолжск ЭЧ», «Нижневолжск ППЖТ.2» and «…ППЖТ1» are parks of Нижневолжск, their
// tracks «Порт 40»…; stations a hyphen names stay apart (Краснодар-1 and -2, Москва-Пасс- and
// Москва-Сорт-Киевская, Успенская and Успенская-II).
void parks_by_name(const std::string& route, const sg::RouteLine& line) {
    const auto& in = *line.infra;
    const auto station = [&](const std::string& name) {
        for (std::size_t i = 0; i < in.stations.size(); ++i)
            if (in.stations[i].name == name) return static_cast<sg::StationId>(i);
        return sg::StationId::none;
    };
    const auto apart = [&](const std::string& a, const std::string& b) {
        check(station(a) != sg::StationId::none && station(b) != sg::StationId::none, route + ": «" + a + "» and «" + b + "» stay two stations");
    };
    if (route == "Chernyshevsk_RTS") {
        const auto* st = line.stations.find("Нижневолжск");
        check(st != nullptr, "Chernyshevsk: Нижневолжск");
        if (!st) return;
        for (const char* park : {"Порт", "ЭЧ", "ППЖТ.2", "ППЖТ1"})
            check(std::find(st->parks.begin(), st->parks.end(), park) != st->parks.end(), std::string("Нижневолжск has its park «") + park + "»");
        check(station("Нижневолжск ЭЧ") == sg::StationId::none && station("Нижневолжск (Порт)") == sg::StationId::none,
              "the parks are no stations of their own");
        check(line.stations.find("Нижневолжск ЭЧ") == st, "a park's own name finds its station");
        bool port = false;
        for (const auto& tr : st->tracks) port = port || (tr.park == "Порт" && tr.number.rfind("Порт ", 0) == 0);
        check(port, "the port's tracks are «Порт N»");
        const auto id = station("Нижневолжск");
        bool section = false;
        for (const auto& sec : in.sections) section = section || (sec.station == id && sec.name.rfind("Порт ", 0) == 0 && sec.name.ends_with("П"));
        check(section, "a port track's section is «Порт NП»");
    }
    // One station under two spellings (derive_stations' doubles): one console, either name finds it.
    const auto one = [&](const std::string& a, const std::string& b) {
        const auto* st = line.stations.find(a);
        check(st != nullptr && st == line.stations.find(b), route + ": «" + a + "» and «" + b + "» are one station");
        check((station(a) != sg::StationId::none) != (station(b) != sg::StationId::none), route + ": «" + a + "», «" + b + "»: one of the two names on the line");
    };
    if (route == "Chernyshevsk_RTS") {
        one("Каспийск - Курорт", "Каспийск-Курорт");
        one("Каспийск - Грузовой", "Каспийск-Грузовой");
        one("Рзд. 1412Км", "Рзд. 1412 км");
        apart("Каспийск - Курорт", "Каспийск - Грузовой");
    }
    if (route == "Novokuznetsk") {
        one("Водный", "рзд. Водный");
        one("Космический", "рзд. Космический");
        one("Абагуровский", "рзд. Абагуровский");
        one("Атамановский", "рзд. Атамановский");
    }
    if (route == "Kuban_RTS") {
        apart("Краснодар-1", "Краснодар-2");
        // No departure round a track's exit signal over a park's tracks (testers 2026-12-22: НМIС to
        // «ЧД» offered over the park's 14 or 12 and 12А, round НI); the reception onto 1н stays.
        std::size_t round = 0, onto_1n = 0;
        for (const auto& r : in.routes) {
            if (r.key.rfind("Краснодар-2:НМIС-Витаминкомбинат", 0) == 0) ++round;
            if (r.key == "Краснодар-2:НМIС-1нП") ++onto_1n;
        }
        check(round == 0, "Краснодар-2: no departure from НМIС round НI (" + std::to_string(round) + ")");
        check(onto_1n == 1, "Краснодар-2: НМIС receives onto 1н");
    }
    if (route == "Kievskij_hod_RTS") apart("Москва-Пасс-Киевская", "Москва-Сорт-Киевская");
    if (route == "Uspensk_RTS") apart("Успенская", "Успенская-II");
}

// No stretch from a place back to itself on any installed route (2026-12-20: Kievskij's «Сухиничи-Главные —
// Сухиничи-Главные», «Ямполь — Ямполь» to a crossover out on the line; docs "Stretches"). Each station's
// sections have names of their own (a park's tracks carry its name: «Порт 40П» beside «40П»).
void no_stretch_to_itself(const std::filesystem::path& root) {
    std::error_code ec;
    std::vector<std::string> routes;
    for (const auto& entry : std::filesystem::directory_iterator(root / "ROUTES", ec))
        if (entry.is_directory(ec)) routes.push_back(entry.path().filename().string());
    std::sort(routes.begin(), routes.end());
    std::size_t built = 0;
    for (const auto& name : routes) {
        const auto loaded = load(root, name);
        if (!loaded.line) {
            std::printf("  %s: not built (%s)\n", name.c_str(), loaded.error.c_str());
            continue;
        }
        ++built;
        const auto& in = *loaded.line->infra;
        std::size_t loops = 0;
        for (const auto& stretch : in.stretches)
            if (stretch.a != sg::StationId::none && stretch.a == stretch.b) {
                ++loops;
                std::printf("    %s: %s\n", name.c_str(), stretch.name.c_str());
            }
        std::printf("  %s: %zu places, %zu stretches, %zu from a place back to itself\n", name.c_str(), in.stations.size(), in.stretches.size(), loops);
        check(loops == 0, name + ": no stretch from a place back to itself (" + std::to_string(loops) + ")");
        std::set<std::pair<sg::StationId, std::string>> names;
        std::set<std::string> keys;
        std::size_t twice = 0;
        for (const auto& sec : in.sections) {
            if (sec.station != sg::StationId::none && !names.insert({sec.station, sec.name}).second) {
                ++twice;
                std::printf("    %s: «%s» twice at «%s»\n", name.c_str(), sec.name.c_str(), in.stations[static_cast<std::size_t>(sec.station)].name.c_str());
            }
            if (!keys.insert(sec.key).second) ++twice;
        }
        check(twice == 0, name + ": each station's section names and every key once (" + std::to_string(twice) + " twice)");
        parks_by_name(name, *loaded.line);
        three_yellows_on_route(name, *loaded.line->infra);
        if (std::string(name) == "Pavlovsk_RTS") automatic_station_signals(*loaded.line->infra);
        variant_buttons(*loaded.line->infra, name);
    }
    std::printf("  stretches checked on %zu of %zu installed routes\n", built, routes.size());
}

} // namespace

// A diamond crossing (Infrastructure::crossings, docs "Diamonds"): track 3 and track II made to cross at
// grade between their exit signals (on a real route the derivation finds such a crossing on the
// track; here it is written in). One route over it at a time, the second waits; a train on either
// track holds it; the sections stay as they were.
void test_diamond() {
    auto l = double_track(false, false);
    const auto plain = sg::build_route(l.m.t, l.m.rs);
    sg::RouteTrack::Diamond d;
    d.piece[0] = l.p_3;
    d.at[0] = 500.0;
    d.from[0] = 470.0;
    d.to[0] = 530.0;
    d.piece[1] = l.p_ii;
    d.at[1] = 800.0;
    d.from[1] = 770.0;
    d.to[1] = 830.0;
    d.angle_deg = 8.0;
    l.m.t.diamonds.push_back(d);
    const auto built = sg::build_route(l.m.t, l.m.rs);
    check(plain.ok() && built.ok(), "the line with a diamond builds: " + built.error);
    if (!plain.ok() || !built.ok()) return;
    const auto& in = *built.infra;
    check(built.report.diamonds == 1 && in.crossings.size() == 1 && plain.infra->crossings.empty(), "the diamond is the interlocking's crossing");
    bool cut = in.crossings.size() == 1;
    for (int k = 0; cut && k < 2; ++k) {
        const auto tdb = l.m.t.pieces[d.piece[k]].tdb;
        cut = !in.crossings[0].sides[k].empty();
        for (const auto e : in.crossings[0].sides[k])
            for (const auto& span : built.binding.pieces.at(tdb))
                if (span.edge == e) cut = cut && span.from >= d.from[k] - 1.0 && span.to <= d.to[k] + 1.0;
    }
    check(cut, "each side is the track's edges within its span, cut at its ends");
    std::set<std::string> before, after;
    for (const auto& s : plain.infra->sections) before.insert(s.key);
    for (const auto& s : in.sections) after.insert(s.key);
    check(before == after, "the sections are the same as with no diamond");
    same_graph(in, sg::RouteBuildOptions{}.search, "a line with a diamond");
    const auto n = in.signal("А:Н"), nd = in.signal("А:НД");
    const auto* over_3 = in.find_route(n, sg::SignalId::none, in.section("А:3П"), sg::RouteKind::train);
    const auto* over_ii = in.find_route(nd, sg::SignalId::none, in.section("А:IIП"), sg::RouteKind::train);
    check(over_3 && over_ii, "Н → 3П and НД → IIП are routes");
    if (!over_3 || !over_ii) return;
    check(in.crossings_of(static_cast<sg::RouteId>(over_3 - in.routes.data())).size() == 1 &&
              in.crossings_of(static_cast<sg::RouteId>(over_ii - in.routes.data())).size() == 1,
          "both run over the diamond, each over its own side");
    sg::World world(built.infra, sg::game_settings(), 7);
    const auto station = in.station("А");
    world.set_control(station, sg::Control::dsp, 1);
    sg::Field field;
    sg::TickOutput out;
    world.tick(field, out);
    std::uint64_t next_id = 1;
    const auto ask = [&](const sg::SignalId start, const std::string& track) {
        sg::Command c;
        c.id = next_id++;
        c.actor = sg::Actor{1, 1, sg::Role::dsp};
        c.body = sg::SetRoute{start, sg::RouteEnd{sg::SignalId::none, in.section(track)}, sg::RouteKind::train, true, false};
        world.submit(c);
        world.tick(field, out);
        return out.replies.empty() ? sg::Reply{} : out.replies[0];
    };
    const auto standing = [&](const sg::SignalId start) {
        const auto* inst = world.state().from_signal(in, start);
        return inst && (inst->phase == sg::Phase::open || inst->phase == sg::Phase::locked_full || inst->phase == sg::Phase::throwing);
    };
    const auto first = ask(n, "А:3П");
    check(first.outcome == sg::Outcome::done, "Н → 3П is set");
    for (int i = 0; i < 40; ++i) world.tick(field, out);
    const auto second = ask(nd, "А:IIП");
    const auto words = sg::describe(second.reasons, in, &world.state());
    // A console's route is refused, as over a section another route holds.
    check(second.outcome == sg::Outcome::refused && !standing(nd), "НД → IIП over the other track of the diamond is refused: " + words);
    check(words.find("враждебный маршрут Н → 3П") != std::string::npos, "the reason names the route that holds the diamond: " + words);
    for (int i = 0; i < 20; ++i) world.tick(field, out);
    check(!standing(nd) && world.state().signals[ix(nd)].shown == sg::Aspect::red, "НД stays closed while Н → 3П stands");
    // Н → 3П cancelled: НД → IIП, queued, is set.
    if (const auto* inst = world.state().from_signal(in, n)) {
        sg::Command c;
        c.id = next_id++;
        c.actor = sg::Actor{1, 1, sg::Role::dsp};
        c.body = sg::CancelRoute{inst->id};
        world.submit(c);
    }
    for (int i = 0; i < 120; ++i) world.tick(field, out);
    const auto again = ask(nd, "А:IIП");
    for (int i = 0; i < 40; ++i) world.tick(field, out);
    check(world.state().from_signal(in, n) == nullptr && again.outcome == sg::Outcome::done && standing(nd),
          "with Н → 3П cancelled, НД → IIП takes the diamond");
    // A train come onto track 3's side of it: НД closes.
    sg::TrainExtent on_3;
    on_3.train = sg::TrainId{2002};
    on_3.number = "2002";
    on_3.kind = 1;
    on_3.dir = +1;
    on_3.standing = true;
    for (double at = 490.0; at <= 515.0; at += 5.0)
        if (const auto e = built.binding.edge_at(l.m.t.pieces[l.p_3].tdb, at);
            e != sg::no_edge && std::find(on_3.edges.begin(), on_3.edges.end(), e) == on_3.edges.end())
            on_3.edges.push_back(e);
    field.extents = {on_3};
    for (int i = 0; i < 5; ++i) world.tick(field, out);
    check(world.state().signals[ix(nd)].shown == sg::Aspect::red, "a train on the other track of the diamond closes НД");
    // The server's own route over the other side waits while the train stands there, and is set once it is gone.
    sg::World fresh(built.infra, sg::game_settings(), 9);
    fresh.tick(field, out);
    sg::Command c;
    c.id = 1;
    c.actor = sg::Actor{0, 0, sg::Role::server};
    c.body = sg::SetRoute{nd, sg::RouteEnd{sg::SignalId::none, in.section("А:IIП")}, sg::RouteKind::train, true, false};
    fresh.submit(c);
    fresh.tick(field, out);
    const auto under = out.replies.empty() ? sg::Reply{} : out.replies[0];
    const auto under_words = sg::describe(under.reasons, in, &fresh.state());
    check(under.outcome == sg::Outcome::queued, "the server's НД → IIП waits while a train stands on the diamond's other track: " + under_words);
    check(under_words.find("секция 3П занята (поезд 2002)") != std::string::npos,
          "the reason names the other track's section and the train: " + under_words);
    field.extents.clear();
    for (int i = 0; i < 40; ++i) fresh.tick(field, out);
    const auto* got = fresh.state().from_signal(in, nd);
    check(got && got->phase != sg::Phase::waiting, "the train gone, it is set");
}

// A train signal's white lens its heads' type names do not say is read from the route's sigcfg
// (sg::add_white_lenses, rules 16: the invitation is asked only where the mast has that lens). The
// types as the routes' own are: T_Head_YR_Gx_N has a white lens under its green and a route indicator's
// small lamps, T_Head_YR_G_N the indicator alone, T_Head_YRY is an additional entry signal's yellow,
// red, yellow.
void test_white_lenses() {
    const auto config = formats::parse_signal_config(R"(SIMISA@@@@@@@@@@JINX0G0t______
LightsTab ( 6
	LightsTabEntry ( "Red Light" colour ( 255 255 20 28 ) )
	LightsTabEntry ( "Yellow Light" colour ( 255 255 142 13 ) )
	LightsTabEntry ( "Green Light" colour ( 255 0 255 130 ) )
	LightsTabEntry ( "White Light" colour ( 255 215 243 255 ) )
	LightsTabEntry ( "Blue Light" colour ( 255 31 117 254 ) )
	LightsTabEntry ( "Route Light" colour ( 255 255 215 183 ) )
)
SignalTypes ( 6
	SignalType ( "T_Head_YR_Gx_N"
		SignalFnType ( NORMAL )
		SignalLights ( 5
			SignalLight ( 0 "Yellow Light" Position ( 0 3 0 ) Radius ( 0.49 ) )
			SignalLight ( 1 "Red Light" Position ( 0 2.7 0 ) Radius ( 0.49 ) )
			SignalLight ( 2 "Green Light" Position ( 0 2.4 0 ) Radius ( 0.49 ) )
			SignalLight ( 3 "Route Light" Position ( 0.1 1.5 0 ) Radius ( 0.048 ) )
			SignalLight ( 4 "White Light" Position ( 0 2.1 0 ) Radius ( 0.49 ) )
		)
		SignalDrawStates ( 2
			SignalDrawState ( 0 "Red" DrawLights ( 1 DrawLight ( 1 ) ) )
			SignalDrawState ( 1 "White" DrawLights ( 1 DrawLight ( 4 ) ) )
		)
		SignalAspects ( 2
			SignalAspect ( STOP_AND_PROCEED "Red" )
			SignalAspect ( RESTRICTING "White" )
		)
	)
	SignalType ( "T_Head_YR_G_N"
		SignalFnType ( NORMAL )
		SignalLights ( 4
			SignalLight ( 0 "Yellow Light" Position ( 0 3 0 ) Radius ( 0.49 ) )
			SignalLight ( 1 "Red Light" Position ( 0 2.7 0 ) Radius ( 0.49 ) )
			SignalLight ( 2 "Green Light" Position ( 0 2.4 0 ) Radius ( 0.49 ) )
			SignalLight ( 3 "Route Light" Position ( 0.1 1.5 0 ) Radius ( 0.048 ) )
		)
		SignalDrawStates ( 2
			SignalDrawState ( 0 "Red" DrawLights ( 1 DrawLight ( 1 ) ) )
			SignalDrawState ( 1 "White" DrawLights ( 1 DrawLight ( 3 ) ) )
		)
		SignalAspects ( 2
			SignalAspect ( STOP_AND_PROCEED "Red" )
			SignalAspect ( RESTRICTING "White" )
		)
	)
	SignalType ( "T_Head_YRY"
		SignalFnType ( NORMAL )
		SignalLights ( 3
			SignalLight ( 0 "Yellow Light" Position ( 0 3 0 ) Radius ( 0.49 ) )
			SignalLight ( 1 "Red Light" Position ( 0 2.7 0 ) Radius ( 0.49 ) )
			SignalLight ( 2 "Yellow Light" Position ( 0 2.4 0 ) Radius ( 0.49 ) )
		)
		SignalDrawStates ( 1
			SignalDrawState ( 0 "Stop" DrawLights ( 1 DrawLight ( 1 ) ) )
		)
		SignalAspects ( 2
			SignalAspect ( STOP_AND_PROCEED "Stop" )
			SignalAspect ( RESTRICTING "Stop" )
		)
	)
	SignalType ( "T_Small_WB"
		SignalFnType ( NORMAL )
		SignalLights ( 2
			SignalLight ( 0 "White Light" Position ( 0 1 0 ) Radius ( 0.3 ) )
			SignalLight ( 1 "Blue Light" Position ( 0 0.7 0 ) Radius ( 0.3 ) )
		)
		SignalDrawStates ( 2
			SignalDrawState ( 0 "Blue" DrawLights ( 1 DrawLight ( 1 ) ) )
			SignalDrawState ( 1 "White" DrawLights ( 1 DrawLight ( 0 ) ) )
		)
		SignalAspects ( 2
			SignalAspect ( STOP_AND_PROCEED "Blue" )
			SignalAspect ( RESTRICTING "White" )
		)
	)
	SignalType ( "T_Head_I"
		SignalFnType ( DISTANCE )
		SignalLights ( 1
			SignalLight ( 0 "White Light" Position ( 0 1.8 0 ) Radius ( 0.49 ) )
		)
		SignalDrawStates ( 1
			SignalDrawState ( 0 "White" DrawLights ( 1 DrawLight ( 0 SignalFlags ( FLASHING ) ) ) )
		)
		SignalAspects ( 1
			SignalAspect ( RESTRICTING "White" )
		)
	)
	SignalType ( "T_Head_Route_1"
		SignalFnType ( INFO )
		SignalLights ( 1
			SignalLight ( 0 "Route Light" Position ( 0 4 0 ) Radius ( 0.048 ) )
		)
		SignalDrawStates ( 1
			SignalDrawState ( 0 "On" DrawLights ( 1 DrawLight ( 0 ) ) )
		)
		SignalAspects ( 1
			SignalAspect ( CLEAR_2 "On" )
		)
	)
)
)");
    check(config.ok() && config.types.size() == 6, "the white lenses' sigcfg parses: " + config.error);
    formats::TrackDatabase tdb;
    const auto item = [&](const char* type) {
        formats::TrackItem made;
        made.kind = formats::TrackItemKind::signal;
        made.name = type;
        tdb.items.push_back(made);
        return static_cast<std::uint32_t>(tdb.items.size() - 1);
    };
    sg::RouteTrack track;
    const auto placed = [&](const std::uint32_t piece, const double offset, const int dir, const std::string& lenses, std::vector<std::uint32_t> items) {
        sg::RouteTrack::Signal s;
        s.piece = piece;
        s.offset = offset;
        s.dir = dir;
        s.lenses = lenses;
        s.items = std::move(items);
        track.signals.push_back(std::move(s));
    };
    // Each on a piece of its own: nothing stands beside it.
    const auto mast = [&](const std::string& lenses, std::vector<std::uint32_t> items) {
        placed(static_cast<std::uint32_t>(track.signals.size()), 0.0, +1, lenses, std::move(items));
    };
    mast("ЖКЗ", {item("T_Head_YR_Gx_N")});                   // 0: the white lens the name does not say
    mast("ЖКЖ", {item("T_Head_YRY")});                       // 1: an additional entry signal, no white lens
    mast("ЖКЗ", {item("T_Head_YR_G_N")});                    // 2: a route indicator's lamps alone
    mast("ЗЖКБ", {item("t_head_yr_gx_n")});                  // 3: the white among its letters already
    mast("", {item("T_Head_YR_Gx_N")});                      // 4: no letters read
    mast("СБ", {item("T_Small_WB")});                        // 5: a shunting signal
    mast("ЖКЖ", {item("T_Head_YRY"), item("T_Small_WB")});   // 6: a shunting head with the white on the same mast
    mast("ЖКЖ", {item("T_Head_YRY"), item("T_Missing"), 99}); // 7: a type sigcfg has not, an item that is not there
    mast("ЖКЗ", {item("t_head_YR_GX_n")});                   // 8: the type's name in another case
    // The white lens standing apart: a head of one white lamp (the routes' T_Head_I), a signal item of
    // its own beside the mast's.
    placed(100, 250.0, +1, "ЖКЖ", {item("T_Head_YRY")});     // 9: its white head 1.3 m along the piece
    placed(100, 251.3, +1, "Б", {item("T_Head_I")});         // 10
    placed(101, 250.0, +1, "ЖКЖ", {item("T_Head_YRY")});     // 11: the white head beside it faces the other way
    placed(101, 251.3, -1, "Б", {item("T_Head_I")});         // 12
    placed(102, 250.0, +1, "ЖКЖ", {item("T_Head_YRY")});     // 13: the white head 12 m along
    placed(102, 262.0, +1, "Б", {item("T_Head_I")});         // 14
    placed(103, 250.0, +1, "ЖКЖ", {item("T_Head_YRY")});     // 15: the white head of another piece
    placed(104, 251.3, +1, "Б", {item("T_Head_I")});         // 16
    placed(105, 250.0, -1, "ЖКЖ", {item("T_Head_YRY")});     // 17: a shunting signal and a route indicator beside it
    placed(105, 248.0, -1, "СБ", {item("T_Small_WB")});      // 18
    placed(105, 252.0, -1, "", {item("T_Head_Route_1")});    // 19
    placed(106, 250.0, -1, "ЖКЖ", {item("T_Head_YRY")});     // 20: beside it a signal of a white and a blue head
    placed(106, 247.0, -1, "СБ", {item("T_Head_I"), item("T_Small_WB")}); // 21
    sg::add_white_lenses(track, tdb, config);
    const auto lenses = [&](const std::size_t i) { return track.signals[i].lenses; };
    check(lenses(0) == "ЖКЗБ", "a white lens the type's name does not say is added below the others: " + lenses(0));
    check(lenses(1) == "ЖКЖ", "yellow, red, yellow stays without one: " + lenses(1));
    check(lenses(2) == "ЖКЗ", "a route indicator's small lamps are no lens: " + lenses(2));
    check(lenses(3) == "ЗЖКБ", "letters with the white already are left as they are: " + lenses(3));
    check(lenses(4).empty(), "a signal with no letters read gets none: " + lenses(4));
    check(lenses(5) == "СБ", "a shunting signal is left as it is: " + lenses(5));
    check(lenses(6) == "ЖКЖБ", "a white lens of another head on the mast counts: " + lenses(6));
    check(lenses(7) == "ЖКЖ", "an unknown type and an item that is not there add nothing: " + lenses(7));
    check(lenses(8) == "ЖКЗБ", "the type is found whatever the case of its name: " + lenses(8));
    check(lenses(9) == "ЖКЖБ" && lenses(10) == "Б", "a white head beside the mast, on its piece and facing its way, is the mast's lens: " + lenses(9));
    check(lenses(11) == "ЖКЖ", "a white head facing the other way is not: " + lenses(11));
    check(lenses(13) == "ЖКЖ", "nor one 12 m along: " + lenses(13));
    check(lenses(15) == "ЖКЖ", "nor one of another piece: " + lenses(15));
    check(lenses(17) == "ЖКЖ", "a shunting signal and a route indicator beside the mast are no lens of it: " + lenses(17));
    check(lenses(20) == "ЖКЖ", "nor the white lamp of a signal that has a blue one: " + lenses(20));
    // The interlocking's question by those letters (rules 16).
    sg::Signal with, without, unread;
    with.lenses = lenses(0);
    without.lenses = lenses(1);
    check(sg::invitation_light(with) && !sg::invitation_light(without) && sg::invitation_light(unread),
          "the invitation's light by the letters: there, not there, not refused where no letters were read");
}

int main(int argc, char** argv) {
    core::Utf8CommandLine command_line(argc, argv);
    core::utf8_console();
    ui::set_ui_language(ui::UiLanguage::russian);
    if (argc > 2 && std::string(argv[1]) == "--report") {
        std::string route = "Kuban_RTS";
        sg::RouteBuildOptions options;
        std::vector<std::string> stations;
        bool route_given = false;
        for (int i = 3; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--slack" && i + 1 < argc) options.search.variant_slack = static_cast<std::uint32_t>(std::atoi(argv[++i]));
            else if (a == "--variants" && i + 1 < argc) options.search.max_variants = static_cast<std::uint32_t>(std::atoi(argv[++i]));
            else if (!route_given) {
                route = a;
                route_given = true;
            } else stations.push_back(a);
        }
        const auto loaded = load(core::utf8_path(argv[2]), route, options);
        if (!loaded.line) {
            std::fprintf(stderr, "%s\n", loaded.error.c_str());
            return 1;
        }
        print_report(loaded, route);
        for (const auto& name : stations) print_station(*loaded.line, name);
        return 0;
    }
    test_station();
    test_park_on_stretch();
    test_two_spellings();
    test_three_yellows();
    test_diamond();
    test_rules5();
    test_variants();
    test_wye();
    test_wye_by_names();
    test_repairs();
    test_names();
    test_world();
    test_occupancy();
    test_way();
    test_way_inside_a_route();
    test_text();
    test_white_lenses();
    test_wire();
    if (argc > 1) content(core::utf8_path(argv[1]));
    if (failures == 0) std::printf("signalling route: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
