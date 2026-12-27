// The station diagram's builder (diagram/builder.hpp, stage 1a of
// docs/native-signalling-implementation.md): synthetic stations (through,
// junction, terminal, a hump's ladder) laid out with no crossing the track
// does not force and the main tracks I/II between the others; edits that
// stay true when the station is built again and one whose object is gone
// reported; the author's section names; a park's view with stubs to its
// neighbours; the layout read back by the consoles' reader; a double slip
// (английская стрелка) drawn as one symbol, the level piece behind it joined
// at both its ends, no crossing but its centre; a hump's bowl drawn at the
// station's scale (each track at least 0.75 of a column to 90 m); two tracks
// side by side on the ground with no empty row between them where a line may
// step at a switch, and why a row stays where none may.
//
// With a game folder (argv[1]): Краснодар-1 on Kuban laid out with no hand
// edits (every switch and track, both real crossings kept, no bad switch,
// its size, time and its parks' labels within bounds, its sorting park 19-24
// at the station's scale), and every station of
// Kuban and Uspensk (Kuban's with no bad switch); Kuban's consoles where
// the testers found faults (2026-12-21: Ведмидивка, Староминская-Тимашевская,
// Титаровка, the platforms); on Chernyshevsk no place with tracks and no
// switch taken for a station («Снятая К/С Лопухи»).

#include "crash_stack.hpp"

#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/diagram/builder.hpp>
#include <openrts/diagram/layout.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/signalling/derive_stations.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace {

using namespace openrts;
using diagram::SignalKind;
using diagram::Slice;

int failures = 0;
// The last check passed, for a crash's report (CI's Windows runner crashed in this test with
// nothing printed, 2026-12-21; it did not crash here).
int checks_done = 0;
std::string last_check;

void check(const bool ok, const std::string& what) {
    ++checks_done;
    last_check = what;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

// A slice written by hand: nodes at metres, pieces as polylines between them.
struct Maker {
    Slice s;
    std::uint32_t next_tdb = 1;
    std::uint32_t next_uid = 100;

    std::uint32_t node(const Slice::Node::Kind kind, const double x, const double z, const std::string& beyond = {}) {
        Slice::Node n;
        n.kind = kind;
        n.x = x;
        n.z = z;
        n.beyond = beyond;
        if (kind == Slice::Node::Kind::switch_) {
            n.tdb = next_tdb++;
            n.uid = next_uid++;
        }
        s.nodes.push_back(n);
        return static_cast<std::uint32_t>(s.nodes.size() - 1);
    }
    std::uint32_t sw(const double x, const double z) { return node(Slice::Node::Kind::switch_, x, z); }
    std::uint32_t end(const double x, const double z) { return node(Slice::Node::Kind::end, x, z); }
    std::uint32_t cut(const double x, const double z, const std::string& beyond) { return node(Slice::Node::Kind::cut, x, z, beyond); }

    int track(const std::string& number, const bool main = false, const std::string& park = {}) {
        s.tracks.push_back({number, park, {}, main, false});
        if (!park.empty() && std::find(s.parks.begin(), s.parks.end(), park) == s.parks.end()) s.parks.push_back(park);
        return static_cast<int>(s.tracks.size() - 1);
    }

    // A piece from a to b through `via`; its node ports: `pa`, `pb` (0 stem, 1 plus, 2 minus).
    std::uint32_t edge(const std::uint32_t a, const int pa, const std::uint32_t b, const int pb, const int track = -1,
                       const std::vector<std::array<double, 2>>& via = {}) {
        Slice::Edge e;
        e.a = a;
        e.b = b;
        e.line.push_back({s.nodes[a].x, s.nodes[a].z});
        for (const auto& p : via) e.line.push_back(p);
        e.line.push_back({s.nodes[b].x, s.nodes[b].z});
        for (std::size_t i = 1; i < e.line.size(); ++i)
            e.length += std::hypot(e.line[i][0] - e.line[i - 1][0], e.line[i][1] - e.line[i - 1][1]);
        e.tdb = next_tdb++;
        e.from = 0.0;
        e.to = e.length;
        e.track = track;
        if (track >= 0) e.parts.push_back({track, 0.0, e.length});
        s.edges.push_back(e);
        const auto id = static_cast<std::uint32_t>(s.edges.size() - 1);
        s.nodes[a].edges[pa] = id;
        s.nodes[b].edges[pb] = id;
        return id;
    }

    void signal(const std::uint32_t edge, const double at, const int dir, const std::string& name, const SignalKind kind,
                const std::string& lenses = "ЖЗКБ") {
        Slice::Signal g;
        g.edge = edge;
        g.at = at;
        g.dir = dir;
        g.name = name;
        g.kind = kind;
        g.lenses = lenses;
        s.signals.push_back(g);
    }
};

// The row a track's number stands on.
std::optional<double> track_row(const diagram::Layout& layout, const std::string& number) {
    for (const auto& l : layout.track_labels)
        if (l.text == number) return l.at.y;
    return std::nullopt;
}

void expect_clean(const diagram::BuildResult& built, const std::string& name) {
    const auto& r = built.report;
    check(r.switches_placed == r.switches, name + ": every switch placed");
    check(r.tracks_placed == r.tracks, name + ": every track placed (" + std::to_string(r.tracks_placed) + "/" + std::to_string(r.tracks) + ")");
    check(r.signals_placed == r.signals, name + ": every signal placed");
    check(r.extra_crossings == 0, name + ": no crossing the track does not force (" + std::to_string(r.extra_crossings) + ")");
    check(r.overlaps == 0, name + ": no pieces over one another (" + std::to_string(r.overlaps) + ")");
    check(r.bad_switches == 0, name + ": every switch's ways part (" + std::to_string(r.bad_switches) + ")");
    check(r.whole.overlaps == 0, name + ": no labels overlap at 1920 × 1080 (" + std::to_string(r.whole.overlaps) + ")");
    // Read back as the consoles read their layouts.
    const auto text = diagram::write_layout(built.layout, &built.source, name);
    const auto back = diagram::parse_layout(text);
    check(back.ok(), name + ": its layout reads back: " + back.error);
    if (back.ok()) {
        check(back.layout->tracks.size() == built.layout.tracks.size(), name + ": the same pieces read back");
        check(back.layout->switches.size() == built.layout.switches.size(), name + ": the same switches read back");
        check(back.layout->signals.size() == built.layout.signals.size(), name + ": the same signals read back");
    }
}

// A double-track through station: main I (odd, west to east) and II, track 3
// south of I, track 4 north of II, a crossover I–II at each end.
Maker through_station(const bool with_track_6 = false) {
    Maker m;
    const int tI = m.track("I", true), tII = m.track("II", true), t3 = m.track("3"), t4 = m.track("4");
    const auto cIw = m.cut(-900, 0, "Западная"), cIe = m.cut(900, 0, "Восточная");
    const auto cIIw = m.cut(-900, 5, "Западная"), cIIe = m.cut(900, 5, "Восточная");
    // On I: the crossover's switch, then track 3's; on II the same mirrored.
    const auto x1 = m.sw(-600, 0), s3w = m.sw(-450, 0), s3e = m.sw(450, 0), x3 = m.sw(600, 0);
    const auto x2 = m.sw(-560, 5), s4w = m.sw(-420, 5), s4e = m.sw(420, 5), x4 = m.sw(560, 5);
    const auto eIw = m.edge(cIw, 0, x1, 0);
    m.edge(x1, 1, s3w, 0);
    const auto eI = m.edge(s3w, 1, s3e, 1, tI);
    m.edge(s3e, 0, x3, 1);
    const auto eIe = m.edge(x3, 0, cIe, 0);
    const auto e3 = m.edge(s3w, 2, s3e, 2, t3, {{-400, -5}, {400, -5}});
    m.edge(cIIw, 0, x2, 1);
    m.edge(x2, 0, s4w, 0);
    const auto eII = m.edge(s4w, 1, s4e, 1, tII);
    m.edge(s4e, 0, x4, 0);
    const auto eIIe = m.edge(x4, 1, cIIe, 0);
    std::uint32_t e4 = 0;
    if (with_track_6) {
        // A siding off track 4: the station grows, the edits must still hold.
        const int t6 = m.track("6");
        const auto s6 = m.sw(-300, 10);
        const auto end6 = m.end(200, 15);
        e4 = m.edge(s4w, 2, s6, 0, t4, {{-370, 10}});
        m.edge(s6, 1, s4e, 2, t4, {{370, 10}});
        m.edge(s6, 2, end6, 0, t6, {{-250, 15}});
    } else
        e4 = m.edge(s4w, 2, s4e, 2, t4, {{-370, 10}, {370, 10}});
    m.edge(x1, 2, x2, 2);
    m.edge(x4, 2, x3, 2);
    // Entry signals at the cuts (odd on I eastward, even on II westward), exits at the tracks' ends.
    m.signal(eIw, 10, +1, "Н", SignalKind::entry);
    m.signal(eIIe, m.s.edges[eIIe].length - 10, -1, "Ч", SignalKind::entry);
    m.s.nodes[cIw].signal = 0;
    m.s.nodes[cIIe].signal = 1;
    m.signal(eI, m.s.edges[eI].length - 20, +1, "НI", SignalKind::exit);
    m.signal(e3, m.s.edges[e3].length - 20, +1, "Н3", SignalKind::exit);
    m.signal(eII, 20, -1, "ЧII", SignalKind::exit);
    m.signal(e4, 20, -1, "Ч4", SignalKind::exit);
    m.signal(eI, 20, -1, "ЧI", SignalKind::exit);
    m.signal(eII, m.s.edges[eII].length - 20, +1, "НII", SignalKind::exit);
    (void)eIe;
    return m;
}

// A junction station: from the west a single line, past the station two
// lines, to the north-east and the south-east; track 3 alongside.
Maker junction_station() {
    Maker m;
    const int tI = m.track("I", true), t3 = m.track("3");
    const auto cw = m.cut(-900, 0, "Западная");
    const auto cne = m.cut(1200, 300, "Северная");
    const auto cse = m.cut(1200, -300, "Южная");
    const auto s1 = m.sw(-400, 0), s2 = m.sw(400, 0), sj = m.sw(700, 0);
    const auto ew = m.edge(cw, 0, s1, 0);
    m.edge(s1, 1, s2, 1, tI);
    m.edge(s1, 2, s2, 2, t3, {{-350, -5}, {350, -5}});
    m.edge(s2, 0, sj, 0);
    const auto en = m.edge(sj, 1, cne, 0, -1, {{900, 60}});
    const auto es = m.edge(sj, 2, cse, 0, -1, {{900, -60}});
    m.signal(ew, 10, +1, "Н", SignalKind::entry);
    m.signal(en, m.s.edges[en].length - 10, -1, "ЧС", SignalKind::entry);
    m.signal(es, m.s.edges[es].length - 10, -1, "ЧЮ", SignalKind::entry);
    m.s.nodes[cw].signal = 0;
    m.s.nodes[cne].signal = 1;
    m.s.nodes[cse].signal = 2;
    return m;
}

// A terminal: from the west a line into a fan of four dead-end tracks.
Maker terminal_station() {
    Maker m;
    const auto cw = m.cut(-800, 0, "Западная");
    const auto a = m.sw(-300, 0), b = m.sw(-250, -5), c = m.sw(-250, 5);
    const auto ew = m.edge(cw, 0, a, 0);
    m.edge(a, 2, b, 0, -1, {{-280, -5}});
    m.edge(a, 1, c, 0, -1, {{-280, 5}});
    const double zs[4] = {-10, -5, 5, 10};
    const std::uint32_t from[4] = {b, b, c, c};
    const int port[4] = {2, 1, 2, 1};
    for (int i = 0; i < 4; ++i) {
        const int t = m.track(std::to_string(i + 1));
        const auto e = m.end(400, zs[i]);
        m.edge(from[i], port[i], e, 0, t, {{-200, zs[i]}});
    }
    m.signal(ew, 10, +1, "Н", SignalKind::entry);
    m.s.nodes[cw].signal = 0;
    return m;
}

// A hump's bowl: a lead from the west, a ladder of switches running down to
// the south-east, each sending one track on east at its own row.
Maker hump_station() {
    Maker m;
    const auto cw = m.cut(-600, 0, "Горка");
    std::uint32_t prev = m.sw(-200, 0);
    const auto lead = m.edge(cw, 0, prev, 0);
    for (int k = 0; k < 5; ++k) {
        const int t = m.track(std::to_string(k + 1), false, "Сортировочный парк");
        m.edge(prev, 1, m.end(900, -5.0 * k), 0, t);
        if (k < 4) {
            const auto next = m.sw(-200 + 45.0 * (k + 1), -5.0 * (k + 1));
            m.edge(prev, 2, next, 0);
            prev = next;
        } else {
            const int t6 = m.track("6", false, "Сортировочный парк");
            m.edge(prev, 2, m.end(900, -25.0), 0, t6, {{-200 + 45.0 * 5, -25.0}});
        }
    }
    m.signal(lead, 10, +1, "М1", SignalKind::shunt, "БС");
    return m;
}

// Two parks one after the other on a line: park А with tracks 1 and 2, then
// park Б with tracks 3 and 4.
Maker two_parks() {
    Maker m;
    const auto cw = m.cut(-1500, 0, "Западная"), ce = m.cut(1500, 0, "Восточная");
    const int t1 = m.track("1", false, "Парк А"), t2 = m.track("2", false, "Парк А");
    const int t3 = m.track("3", false, "Парк Б"), t4 = m.track("4", false, "Парк Б");
    const auto a1 = m.sw(-1100, 0), a2 = m.sw(-300, 0), b1 = m.sw(300, 0), b2 = m.sw(1100, 0);
    m.edge(cw, 0, a1, 0);
    m.edge(a1, 1, a2, 1, t1);
    m.edge(a1, 2, a2, 2, t2, {{-1050, -5}, {-350, -5}});
    m.edge(a2, 0, b1, 0);
    m.edge(b1, 1, b2, 1, t3);
    m.edge(b1, 2, b2, 2, t4, {{350, 5}, {1050, 5}});
    m.edge(b2, 0, ce, 0);
    return m;
}

// A double slip (английская стрелка) between three lines, as a route's author
// lays one: four switches about 21 m apart, the two through pieces crossing
// at its centre at 1/9, the two slip curves beside them. Its level line (z 0)
// runs east into track 5 and west, past a piece of 129.5 m (shorter than a
// body), to switch S on a ladder from track 3 down to track 7, whose minus
// it is; its crossing line comes from track 7 (z −5) and goes on up to track
// 3 (z 5).
struct SlipStation {
    Maker m;
    std::uint32_t lw = 0, le = 0, dw = 0, de = 0, s = 0;
    std::uint32_t level_west = 0; // the piece S–Lw
};

SlipStation slip_station() {
    SlipStation st;
    auto& m = st.m;
    const int t3 = m.track("3"), t5 = m.track("5"), t7 = m.track("7");
    const auto cw = m.cut(-900, 5, "Западная"), ce = m.cut(900, 5, "Восточная");
    const auto a = m.sw(-500, 5), p = m.sw(-185, 5), x = m.sw(45, 5), b = m.sw(500, 5);
    st.s = m.sw(-140, 0);
    const auto q = m.sw(-95, -5), c = m.sw(-45, -5);
    st.lw = m.sw(-10.5, 0);
    st.le = m.sw(10.5, 0);
    st.dw = m.sw(-10.5, -1.17);
    st.de = m.sw(10.5, 1.17);
    const auto end5 = m.end(500, 0), end7 = m.end(500, -5);
    const auto ew = m.edge(cw, 0, a, 0);
    m.edge(a, 1, p, 0, t3);
    m.edge(p, 1, x, 1, t3);
    m.edge(x, 0, b, 1, t3);
    const auto ee = m.edge(b, 0, ce, 0);
    m.edge(a, 2, q, 1, -1, {{-460, -5}});
    m.edge(q, 0, c, 0);
    m.edge(c, 1, end7, 0, t7);
    // The ladder through S, and S's minus: the level piece on to the slip.
    m.edge(p, 2, st.s, 0);
    m.edge(st.s, 1, q, 2);
    st.level_west = m.edge(st.s, 2, st.lw, 0);
    // The slip: its through pieces (plus to plus), its curves (minus to minus).
    m.edge(st.lw, 1, st.le, 1);
    m.edge(st.dw, 1, st.de, 1);
    m.edge(st.lw, 2, st.de, 2);
    m.edge(st.dw, 2, st.le, 2);
    m.edge(st.le, 0, end5, 0, t5);
    m.edge(c, 2, st.dw, 0);
    m.edge(st.de, 0, x, 2);
    m.signal(ew, 10, +1, "Н", SignalKind::entry);
    m.signal(ee, m.s.edges[ee].length - 10, -1, "Ч", SignalKind::entry);
    m.s.nodes[cw].signal = 0;
    m.s.nodes[ce].signal = 1;
    return st;
}

// Two mains 5 m apart along their east part and 10 m along their west one, a dead end, 5, between
// them there, and a crossover by each end. With `with_switches` track 4 leaves II between the two
// parts and track 3 leaves I there, 12 m off on its other side with an island platform between them:
// a line may step a row at those switches.
Maker close_mains(const bool with_switches) {
    Maker m;
    const int tI = m.track("I", true), tII = m.track("II", true), t5 = m.track("5");
    const auto cIw = m.cut(-1200, 0, "Западная"), cIe = m.cut(1300, 0, "Восточная");
    const auto cIIw = m.cut(-1200, 10, "Западная"), cIIe = m.cut(1300, 5, "Восточная");
    const auto x1 = m.sw(-1000, 0), x2 = m.sw(-900, 10), s5 = m.sw(-750, 0), x3 = m.sw(1100, 0), x4 = m.sw(1060, 5);
    m.edge(cIw, 0, x1, 0);
    m.edge(x1, 2, x2, 2);
    m.edge(x1, 1, s5, 0);
    m.edge(cIIw, 0, x2, 1);
    m.edge(s5, 2, m.end(-250, 5), 0, t5, {{-700, 5}});
    m.edge(x3, 0, cIe, 0);
    m.edge(x4, 1, cIIe, 0);
    m.edge(x4, 2, x3, 2);
    if (!with_switches) {
        m.edge(s5, 1, x3, 1, tI);
        m.edge(x2, 0, x4, 0, tII, {{-40, 10}, {60, 5}});
        return m;
    }
    const int t3 = m.track("3"), t4 = m.track("4");
    const auto s3w = m.sw(100, 0), s3e = m.sw(900, 0), s4w = m.sw(-100, 10), s4e = m.sw(980, 5);
    m.edge(s5, 1, s3w, 0);
    const auto eI = m.edge(s3w, 1, s3e, 1, tI);
    const auto e3 = m.edge(s3w, 2, s3e, 2, t3, {{160, -12}, {840, -12}});
    m.edge(s3e, 0, x3, 1);
    m.edge(x2, 0, s4w, 0);
    m.edge(s4w, 1, s4e, 1, tII, {{-40, 10}, {60, 5}});
    m.edge(s4w, 2, s4e, 2, t4, {{-40, 14}, {60, 10}, {920, 10}});
    m.edge(s4e, 0, x4, 0);
    for (const auto& [edge, track, text] : {std::tuple{eI, tI, "Платформа 1"}, std::tuple{e3, t3, "Платформа 2"}}) {
        Slice::Platform p;
        p.text = text;
        p.track = track;
        p.spans.push_back({m.s.edges[edge].tdb, 200.0, 600.0});
        m.s.platforms.push_back(p);
    }
    return m;
}

void synthetic() {
    {
        // Two tracks side by side on the ground with an empty row between them (testers 2026-12-25,
        // Краснодар-1's throat, 2 and 1: «зачем увеличил междупутье?»): the counter first, on a
        // layout with II and what is over it a row up.
        const auto m = through_station();
        const auto built = diagram::build(m.s, {}, diagram::console_spacing);
        check(diagram::spacing_gaps(m.s, built.layout, built.source).empty(), "through station: no empty row between near neighbours");
        const auto rI = track_row(built.layout, "I");
        auto apart = built.layout;
        const auto up = [&](double& y) {
            if (rI && y > *rI + 0.5) y += 1.0;
        };
        for (auto& t : apart.tracks) {
            up(t.a.y);
            up(t.b.y);
        }
        const auto gaps = diagram::spacing_gaps(m.s, apart, built.source);
        const auto wide = std::find_if(gaps.begin(), gaps.end(), [](const auto& g) { return g.upper == "II" && g.lower == "I"; });
        check(wide != gaps.end(), "through station, II a row up: the empty row between I and II found (" + std::to_string(gaps.size()) + ")");
        if (wide != gaps.end())
            check(wide->rows == 1 && wide->upper_row - wide->lower_row == 2 && std::abs(wide->across - 5.0) < 0.5 && wide->metres > 700.0,
                  "through station, II a row up: one row, 5 m apart, its metres (" + std::to_string(wide->metres) + ")");
        // A platform's bar there: the row is its own.
        apart.platforms.push_back({{-1000.0, *rI + 0.7}, {1000.0, *rI + 1.3}, {}});
        check(diagram::spacing_gaps(m.s, apart, built.source).empty(), "through station, a platform between I and II: no empty row");
    }
    for (const bool console : {true, false}) {
        // The builder: II and I a row apart past the switches, one of them stepping a row there,
        // the island between I and 3 as narrow as before, 5 still between them on the west side.
        const std::string name = console ? "close mains, a console's layout" : "close mains";
        const auto options = console ? diagram::console_spacing : diagram::BuildOptions{};
        const auto m = close_mains(true);
        const auto built = diagram::build(m.s, {}, options);
        expect_clean(built, name);
        const auto& g = built.report.near_gaps;
        std::printf("%s: empty rows between near neighbours %zu (%.0f m), left %zu (%.0f m), moves %zu, steps %zu, drawings %zu; islands' gaps %zu left %zu\n", name.c_str(),
                    g.wide, g.metres, g.left, g.metres_left, g.moves, g.steps, g.tries, built.report.island_gaps.wide, built.report.island_gaps.left);
        check(g.wide >= 1 && g.metres > 300.0, name + ": II and I two rows apart before (" + std::to_string(g.metres) + " m)");
        check(g.result == diagram::Report::NearGaps::Result::kept && g.left == 0 && g.steps >= 1, name + ": closed, a line stepping at a switch");
        check(diagram::spacing_gaps(m.s, built.layout, built.source).empty(), name + ": no empty row left between near neighbours");
        const auto rI = track_row(built.layout, "I"), rII = track_row(built.layout, "II"), r3 = track_row(built.layout, "3"), r4 = track_row(built.layout, "4"),
                   r5 = track_row(built.layout, "5");
        check(rI && rII && r3 && r4 && r5, name + ": every track numbered");
        if (rI && rII && r3 && r4 && r5) {
            check(std::abs(*rII - *rI) < 1.5, name + ": II on the row over I (" + std::to_string(*rI) + ", " + std::to_string(*rII) + ")");
            check(std::abs(*rI - *r3) < 1.5, name + ": the island between I and 3 a row apart (" + std::to_string(*r3) + ")");
            check(*r5 > *rI && *r4 > *rII, name + ": 5 over I, 4 over II");
        }
        for (const auto& c : diagram::check_platforms(m.s, built))
            check(c.fault == diagram::PlatformCheck::Fault::none, name + ": its platform drawn on its side (" + diagram::to_string(c.fault) + ")");
        check(diagram::write_layout(diagram::build(m.s, {}, options).layout) == diagram::write_layout(built.layout), name + ": built twice, the same layout");
        // With no switch between the two parts neither line can step: the row stays, 5 what keeps it.
        const auto whole = close_mains(false);
        auto asked = options;
        asked.explain = true;
        const auto kept = diagram::build(whole.s, {}, asked);
        const auto& left = kept.report.near_gaps.gaps;
        check(left.size() == 1 && left.front().why == diagram::SpacingGap::Why::between && left.front().by == "5",
              name + ", no switch there: one empty row left, track 5 between them elsewhere (" + std::to_string(left.size()) + ", " +
                  (left.empty() ? std::string() : std::to_string(static_cast<int>(left.front().why)) + " " + left.front().by) + ")");
        check(diagram::write_layout(diagram::build(whole.s, {}, options).layout) == diagram::write_layout(kept.layout), name + ": asking why changes nothing");
    }
    {
        const auto m = through_station();
        const auto built = diagram::build(m.s);
        expect_clean(built, "through station");
        const auto rI = track_row(built.layout, "I"), rII = track_row(built.layout, "II");
        const auto r3 = track_row(built.layout, "3"), r4 = track_row(built.layout, "4");
        check(rI && rII && r3 && r4, "through station: all four track numbers drawn");
        if (rI && rII && r3 && r4) {
            check(*rI < *rII, "through station: I below II");
            check(*r3 < *rI && *rII < *r4, "through station: I and II in the middle, 3 below, 4 above");
        }
        // The same slice, the same layout.
        const auto again = diagram::build(m.s);
        check(diagram::write_layout(again.layout) == diagram::write_layout(built.layout), "through station: built twice, the same layout");

        // Edits: track 3 one row down, the first switch two columns along.
        std::vector<diagram::Edit> edits;
        edits.push_back({"track:3", diagram::EditKind::row, -1, {}, {}});
        const auto& sw0 = built.source.switches.front();
        const std::string number = built.layout.switches.front().number;
        edits.push_back({"switch:" + number, diagram::EditKind::column, 2, {},
                         std::to_string(sw0.tile_x) + "," + std::to_string(sw0.tile_z) + "," + std::to_string(sw0.uid)});
        const auto edited = diagram::build(m.s, edits);
        check(edited.report.edits_applied == 2 && edited.report.edits_lost == 0,
              "through station: both edits applied (" + std::to_string(edited.report.edits_applied) + ")");
        // Rows from track I's (the lowest row is 0 in every layout).
        const auto r3e = track_row(edited.layout, "3"), rIe = track_row(edited.layout, "I");
        check(r3 && rI && r3e && rIe && std::abs((*r3e - *rIe) - (*r3 - *rI - 1)) < 1e-6, "through station: track 3 one row down");
        const auto column_of = [&](const diagram::BuildResult& b, const std::uint32_t uid) -> std::optional<double> {
            for (std::size_t i = 0; i < b.source.switches.size(); ++i)
                if (b.source.switches[i].uid == uid) return b.layout.switches[i].at.x;
            return std::nullopt;
        };
        // From the station's west end (nothing west of the switch moves).
        const auto west = [](const diagram::Layout& l) {
            double x = 1e300;
            for (const auto& t : l.tracks) x = std::min({x, t.a.x, t.b.x});
            return x;
        };
        const auto c0 = column_of(built, sw0.uid), c1 = column_of(edited, sw0.uid);
        check(c0 && c1 && std::abs((*c1 - west(edited.layout)) - (*c0 - west(built.layout)) - 2.0) < 0.01,
              "through station: the switch two columns along");

        // The station grows a siding: the edits still hold (by the track's
        // number and the switch's place, whatever its number now).
        const auto grown = through_station(true);
        const auto rebuilt_plain = diagram::build(grown.s);
        const auto rebuilt = diagram::build(grown.s, edits);
        check(rebuilt.report.edits_applied == 2 && rebuilt.report.edits_lost == 0, "grown station: both edits still applied");
        const auto g3 = track_row(rebuilt_plain.layout, "3"), g3e = track_row(rebuilt.layout, "3");
        const auto gI = track_row(rebuilt_plain.layout, "I"), gIe = track_row(rebuilt.layout, "I");
        check(g3 && g3e && gI && gIe && std::abs((*g3e - *gIe) - (*g3 - *gI - 1)) < 1e-6, "grown station: track 3 still one row down");
        const auto g0 = column_of(rebuilt_plain, sw0.uid), g1 = column_of(rebuilt, sw0.uid);
        check(g0 && g1 && std::abs((*g1 - west(rebuilt.layout)) - (*g0 - west(rebuilt_plain.layout)) - 2.0) < 0.01,
              "grown station: the switch still two columns along");
        check(track_row(rebuilt.layout, "6").has_value(), "grown station: the new siding drawn");

        // An edit whose object is gone: reported, applied nowhere.
        std::vector<diagram::Edit> gone{{"track:9", diagram::EditKind::row, 1, {}, {}}, {"signal:НМ99", diagram::EditKind::hide, 0, {}, {}}};
        const auto lost = diagram::build(m.s, gone);
        check(lost.report.edits_lost == 2 && lost.report.edits_applied == 0, "an edit of a removed object is reported as lost");
        check(std::any_of(lost.report.lines.begin(), lost.report.lines.end(), [](const std::string& l) { return l.find("track:9") != std::string::npos; }),
              "the lost edit is named in the report");
        check(diagram::write_layout(lost.layout) == diagram::write_layout(built.layout), "a lost edit changes nothing");

        // A hidden signal.
        std::vector<diagram::Edit> hide{{"signal:Н3", diagram::EditKind::hide, 0, {}, {}}};
        const auto hidden = diagram::build(m.s, hide);
        check(hidden.layout.signals.size() + 1 == built.layout.signals.size(), "a hidden signal is not drawn");

        // The author's section names: two switches' sections as one, and one
        // the station has not.
        check(built.layout.switches.size() >= 2, "through station: two switches to name");
        if (built.layout.switches.size() >= 2) {
            const std::string a = built.layout.switches[0].number + "СП", b = built.layout.switches[1].number + "СП";
            const auto pieces_of = [](const diagram::Layout& l, const std::string& section) {
                return std::count_if(l.tracks.begin(), l.tracks.end(), [&](const diagram::TrackPiece& t) { return t.section == section; });
            };
            const auto before = pieces_of(built.layout, a) + pieces_of(built.layout, b);
            std::vector<diagram::Edit> names{{"section:" + a, diagram::EditKind::label, 0, "1-3СП", {}},
                                             {"section:" + b, diagram::EditKind::label, 0, "1-3СП", {}},
                                             {"section:99СП", diagram::EditKind::label, 0, "99-101СП", {}}};
            const auto named = diagram::build(m.s, names);
            check(named.report.edits_applied == 2 && named.report.edits_lost == 1,
                  "section names: two applied, one lost (" + std::to_string(named.report.edits_applied) + "/" + std::to_string(named.report.edits_lost) + ")");
            check(pieces_of(named.layout, a) == 0 && pieces_of(named.layout, b) == 0 && pieces_of(named.layout, "1-3СП") == before && before > 0,
                  "section names: the two switches' pieces carry the author's name");
            check(std::any_of(named.report.lines.begin(), named.report.lines.end(), [](const std::string& l) { return l.find("section:99СП") != std::string::npos; }),
                  "section names: the lost one is named in the report");
            check(named.layout.switches.size() == built.layout.switches.size() && named.report.columns == built.report.columns,
                  "section names: the drawing itself unchanged");
        }
    }
    {
        // A console's own layout (the ДСП's console of a real route): the columns and the rows
        // far apart beside the lamps and the texts, every label with its room at its unit, the
        // neighbours' names over their stubs; the station itself the same.
        const auto m = through_station();
        const auto plain = diagram::build(m.s);
        const auto built = diagram::build(m.s, {}, diagram::console_spacing);
        expect_clean(built, "through station, a console's layout");
        check(plain.layout.xscale == 0.0 && plain.layout.yscale == 0.0, "the overview carries no spacing of its own");
        check(built.layout.xscale == diagram::console_spacing.xscale && built.layout.yscale == diagram::console_spacing.yscale &&
                  built.layout.unit == diagram::console_spacing.unit,
              "a console's layout carries its spacing");
        const auto back = diagram::parse_layout(diagram::write_layout(built.layout, &built.source));
        check(back.ok() && back.layout->xscale == built.layout.xscale && back.layout->yscale == built.layout.yscale &&
                  back.layout->unit == built.layout.unit,
              "and it reads back with the layout");
        check(built.report.whole.labels > plain.report.whole.labels, "its label count takes the switches' numbers too");
        const auto names = [](const diagram::Layout& l) {
            std::vector<std::string> out;
            for (const auto& sw : l.switches) out.push_back("sw " + sw.number);
            for (const auto& sig : l.signals) out.push_back("sig " + sig.name);
            for (const auto& t : l.tracks) out.push_back("sec " + t.section);
            std::sort(out.begin(), out.end());
            out.erase(std::unique(out.begin(), out.end()), out.end());
            return out;
        };
        check(names(built.layout) == names(plain.layout), "the same switches, signals and sections as the overview");
        double x0 = 1e300, x1 = -1e300;
        for (const auto& t : built.layout.tracks) {
            x0 = std::min({x0, t.a.x, t.b.x});
            x1 = std::max({x1, t.a.x, t.b.x});
        }
        check(built.layout.stretch_ends.size() == 2, "both neighbours named");
        for (const auto& e : built.layout.stretch_ends) {
            check(e.at.x >= x0 - 1e-6 && e.at.x <= x1 + 1e-6, "a neighbour's name begins at its stub's end, not past it: " + e.name);
            check(e.at.y - std::floor(e.at.y) > 0.4, "and stands over the stub, clear of the entry signal: " + e.name);
        }
        check(built.layout.view[0] >= x0 - 1.0 && built.layout.view[2] <= x1 + 1.0, "the view keeps no room beside the stubs for the names");
        // In a window as wide as its own unit asks, and in a wider one: nothing overlaps.
        for (const double scale : {1.0, 1.6}) {
            diagram::LabelView view;
            view.xscale = built.layout.xscale;
            view.yscale = built.layout.yscale;
            view.width = (built.layout.view[2] - built.layout.view[0]) * built.layout.xscale * built.layout.unit * scale;
            view.height = (built.layout.view[3] - built.layout.view[1]) * built.layout.yscale * built.layout.unit * scale;
            view.switch_numbers = true;
            const auto count = diagram::count_labels(built.layout, view);
            check(std::abs(count.glyph - built.layout.unit * scale) < 0.01, "the count's unit is the window's");
            check(count.overlaps == 0 && count.over_lamps == 0,
                  "a console's layout: no label over another at " + std::to_string(count.glyph) + " px (" + std::to_string(count.overlaps) + ")");
        }
    }
    {
        // A double slip laid as its author builds one (four switches, four
        // short pieces, the level line on past a piece shorter than a body):
        // one symbol, not two switches drawn as two strokes at once.
        const auto st = slip_station();
        for (const bool console : {false, true}) {
            const auto built = console ? diagram::build(st.m.s, {}, diagram::console_spacing) : diagram::build(st.m.s);
            const std::string name = console ? "double slip, a console's layout" : "double slip";
            expect_clean(built, name);
            const auto& r = built.report;
            check(r.real_crossings == 1 && r.kept_crossings == 1,
                  name + ": its centre the one crossing, kept (" + std::to_string(r.real_crossings) + "/" + std::to_string(r.kept_crossings) + ")");
            const auto at = [&](const std::uint32_t v) -> std::optional<diagram::Point> {
                for (std::size_t i = 0; i < built.source.switches.size(); ++i)
                    if (built.source.switches[i].node == v) return built.layout.switches[i].at;
                return std::nullopt;
            };
            const auto lw = at(st.lw), le = at(st.le), dw = at(st.dw), de = at(st.de), sw = at(st.s);
            check(lw && le && dw && de && sw, name + ": its four switches and S drawn");
            if (!(lw && le && dw && de && sw)) continue;
            check(std::abs(lw->y - le->y) < 1e-6, name + ": its level line's two switches on one row");
            check(dw->y < lw->y && de->y > lw->y && std::abs((de->y - lw->y) - (lw->y - dw->y)) < 1e-6,
                  name + ": the crossing line a row under it at the west end (it comes from track 7), over it at the east");
            check(std::abs(dw->x - lw->x) < 1e-6 && std::abs(de->x - le->x) < 1e-6, name + ": each end's two switches in one column");
            check(le->x > lw->x, name + ": its ends apart, the X between them");
            // The level piece behind it: on the level line's row, S on it, joined at both its ends.
            check(std::abs(sw->y - lw->y) < 1e-6, name + ": S on the level line's row (the piece S–slip level)");
            bool from_s = false, to_slip = false, level = true;
            for (std::size_t i = 0; i < built.layout.tracks.size(); ++i) {
                if (built.source.pieces[i].edge != st.level_west) continue;
                const auto& t = built.layout.tracks[i];
                for (const auto& pnt : {t.a, t.b}) {
                    if (std::abs(pnt.x - sw->x) < 1e-6 && std::abs(pnt.y - sw->y) < 1e-6) from_s = true;
                    if (std::abs(pnt.x - lw->x) < 1e-6 && std::abs(pnt.y - lw->y) < 1e-6) to_slip = true;
                }
                level = level && std::abs(t.a.y - lw->y) < 1e-6 && std::abs(t.b.y - lw->y) < 1e-6;
            }
            check(from_s && to_slip, name + ": the piece S–slip joined at both its ends");
            check(level, name + ": and drawn level");
        }
        // Built again: the same symbol (no order of the switches in it).
        check(diagram::write_layout(diagram::build(st.m.s).layout) == diagram::write_layout(diagram::build(st.m.s).layout), "double slip: built twice, the same layout");
    }
    expect_clean(diagram::build(junction_station().s, {}, diagram::console_spacing), "junction station, a console's layout");
    expect_clean(diagram::build(junction_station().s), "junction station");
    {
        const auto built = diagram::build(terminal_station().s);
        expect_clean(built, "terminal");
        check(built.layout.buffers.size() == 4, "terminal: four buffers (" + std::to_string(built.layout.buffers.size()) + ")");
    }
    {
        const auto built = diagram::build(hump_station().s);
        expect_clean(built, "hump's bowl");
        // The tracks in their order down the ladder.
        bool ordered = true;
        for (int i = 1; i < 6; ++i) {
            const auto a = track_row(built.layout, std::to_string(i)), b = track_row(built.layout, std::to_string(i + 1));
            if (!a || !b || !(*b < *a)) ordered = false;
        }
        check(ordered, "hump's bowl: tracks 1–6 one under another");
    }
    {
        // Every numbered track at the station's scale (dispatchers 2026-12-24: Краснодар-1's
        // sorting tracks a column or two long for 330-710 m, «лучше пусть станция не влезает, чем
        // будет каша»). The bowl's six tracks, 880-1100 m behind its ladder (an access group's dead
        // ends: five columns at most before), each drawn along its level line at least 0.75 of a
        // column to 90 m, with no crossing, overlap or bad switch for it; in the overview and in a
        // console's layout.
        const auto m = hump_station();
        for (const bool console : {false, true}) {
            const auto built = console ? diagram::build(m.s, {}, diagram::console_spacing) : diagram::build(m.s);
            const std::string name = console ? "hump's bowl at the station's scale, a console's layout" : "hump's bowl at the station's scale";
            const auto& r = built.report;
            check(r.extra_crossings == 0 && r.overlaps == 0 && r.bad_switches == 0,
                  name + ": a clean drawing (" + std::to_string(r.extra_crossings) + ", " + std::to_string(r.overlaps) + ", " +
                      std::to_string(r.bad_switches) + ")");
            for (std::size_t t = 0; t < m.s.tracks.size(); ++t) {
                double metres = 0.0, level = 0.0;
                for (const auto& e : m.s.edges)
                    if (e.track == static_cast<int>(t)) metres += e.length;
                const std::string section = m.s.tracks[t].number + "П";
                for (const auto& p : built.layout.tracks)
                    if (p.section == section && std::abs(p.a.y - p.b.y) < 1e-9) level += std::abs(p.b.x - p.a.x);
                const double least = std::floor(0.75 * metres / 90.0) - 1.0;
                std::printf("%s: track %s, %.0f m, %.1f columns level\n", name.c_str(), m.s.tracks[t].number.c_str(), metres, level);
                check(level >= least, name + ": track " + m.s.tracks[t].number + " at least " + std::to_string(least) + " columns (" +
                                          std::to_string(level) + ")");
            }
        }
    }
    {
        const auto m = two_parks();
        const auto built = diagram::build(m.s);
        expect_clean(built, "two parks");
        for (const char* park : {"Парк А", "Парк Б"}) {
            const auto view = diagram::park_view(built, m.s, park);
            std::size_t stubs = 0;
            for (const auto& t : view.tracks) {
                const bool whole = std::any_of(built.layout.tracks.begin(), built.layout.tracks.end(), [&](const auto& u) {
                    return std::abs(u.a.x - t.a.x) < 1e-6 && std::abs(u.a.y - t.a.y) < 1e-6 && std::abs(u.b.x - t.b.x) < 1e-6 &&
                           std::abs(u.b.y - t.b.y) < 1e-6;
                });
                if (!whole) ++stubs;
            }
            check(stubs > 0, std::string(park) + ": a stub toward its neighbour");
            const std::string other = std::string(park) == "Парк А" ? "Парк Б" : "Парк А";
            check(std::any_of(view.stretch_ends.begin(), view.stretch_ends.end(), [&](const auto& e) { return e.name.find(other) != std::string::npos; }),
                  std::string(park) + ": its stub names " + other);
            const auto count = diagram::count_labels(view, {});
            check(count.overlaps == 0, std::string(park) + ": no labels overlap");
            const auto own = std::string(park) == "Парк А" ? std::vector<std::string>{"1", "2"} : std::vector<std::string>{"3", "4"};
            for (const auto& n : own) check(track_row(view, n).has_value(), std::string(park) + ": its track " + n + " numbered");
        }
    }
}

// Uspensk's consoles (testers 2026-12-20, docs "State (2026-12-20, round 3)"): the route and exit
// signals by the throats they guard; Озёрное-I's wye (27, 27А, 27Б, 27В) a triangle, its apex between
// its two switches on the line and off their row; Усть-Богородск's double slips drawn along their X;
// no label over a track's line at Власово (М4 by the crossover 2-4 was), few on the whole route.
void uspensk_consoles(const signalling::RouteTrack& track, const signalling::RouteStations& stations) {
    const auto console = [&](const char* name) -> std::optional<diagram::BuildResult> {
        const auto* st = stations.find(name);
        check(st != nullptr, std::string("Uspensk: ") + name + " found");
        if (!st) return std::nullopt;
        return diagram::build(diagram::slice(track, *st), {}, diagram::console_spacing);
    };
    const auto columns_apart = [](const diagram::Layout& l, const char* signal, const char* sw) {
        const auto* a = l.find_signal(signal);
        const auto* b = l.find_switch(sw);
        return a && b ? std::abs(a->at.x - b->at.x) : 1e9;
    };
    if (const auto o = console("Озёрное-I")) {
        const auto& l = o->layout;
        for (const auto& [signal, sw] : {std::pair{"НI", "8"}, std::pair{"Н2", "12"}}) {
            const double d = columns_apart(l, signal, sw);
            std::printf("Озёрное-I: %s %.1f columns from switch %s\n", signal, d, sw);
            check(d <= 4.0, std::string("Озёрное-I: ") + signal + " by switch " + sw + " (" + std::to_string(d) + " columns)");
        }
        const auto* s11 = l.find_switch("11");
        const auto* s13 = l.find_switch("13");
        const auto* s15 = l.find_switch("15");
        check(s11 && s13 && s15, "Озёрное-I: the wye's switches 11, 13, 15");
        if (s11 && s13 && s15)
            check(std::min(s11->at.x, s13->at.x) < s15->at.x && s15->at.x < std::max(s11->at.x, s13->at.x) && s15->at.y != s11->at.y &&
                      s15->at.y != s13->at.y,
                  "Озёрное-I: the wye a triangle, its apex 15 between 11 and 13, off their row");
        check(o->report.extra_crossings == 0 && o->report.bad_switches == 0, "Озёрное-I: no extra crossing, no bad switch");
    }
    if (const auto l = console("Лесногорск"))
        for (const auto& [signal, sw] : {std::pair{"ЧI", "11"}, std::pair{"НМI", "38"}}) {
            const double d = columns_apart(l->layout, signal, sw);
            std::printf("Лесногорск: %s %.1f columns from switch %s\n", signal, d, sw);
            check(d <= 4.0, std::string("Лесногорск: ") + signal + " by switch " + sw + " (" + std::to_string(d) + " columns)");
        }
    if (const auto u = console("Усть-Богородск"))
        check(u->report.extra_crossings == 0 && u->report.bad_switches == 0,
              "Усть-Богородск: its double slips along their X, no extra crossing, no bad switch (" + std::to_string(u->report.extra_crossings) + ", " +
                  std::to_string(u->report.bad_switches) + ")");
    if (const auto v = console("Власово")) {
        diagram::LabelView window;
        window.width = 2400;
        window.height = 1200;
        window.xscale = v->layout.xscale;
        window.yscale = v->layout.yscale;
        window.switch_numbers = true;
        const auto count = diagram::count_labels(v->layout, window);
        check(count.on_tracks == 0 && count.overlaps == 0, "Власово: no label over a track's line or another label (" + std::to_string(count.on_tracks) + ", " +
                                                               std::to_string(count.overlaps) + ")");
    }
    std::size_t on_tracks = 0, labels = 0;
    for (const auto& st : stations.stations) {
        const auto sl = diagram::slice(track, st);
        if (sl.edges.empty()) continue;
        const auto built = diagram::build(sl, {}, diagram::console_spacing);
        on_tracks += built.report.whole.on_tracks;
        labels += built.report.whole.labels;
    }
    std::printf("Uspensk, the consoles' layouts: %zu labels, %zu over a track's line\n", labels, on_tracks);
    check(on_tracks * 50 <= labels, "Uspensk: labels over a track's line, one in 50 at most (" + std::to_string(on_tracks) + " of " + std::to_string(labels) + ")");
}

// Kuban's consoles (testers 2026-12-21, docs "State (2026-12-21)"): at Ведмидивка track 12 leaves
// switch 28 by its minus through 32 with no crossing (the connector 28-34 drawn past its signal М20
// on the row between); at Староминская-Тимашевская the line 47-49-53 together (49 went down to its
// track 13Д, a huge «V»), 2Д (47's other branch, beside the line on site) crossing nothing, and
// tracks 9, 10 not pulled short beside 7, 8; at Титаровка track 4 as long
// as I beside it, its switch 8 past 22 as on site; the platforms drawn (Тимашевская-1, Деревянковка,
// Староминская-Тимашевская) and read back.
// The rows' second way (build.cpp, lines that may step a row): what decided it, printed for the
// checks by eye (dispatchers 2026-12-24, the spacing between rows).
void print_soft_rows(const std::string& name, const diagram::Report& r) {
    using Result = diagram::Report::SoftRows::Result;
    const auto& s = r.soft_rows;
    const char* why = s.result == Result::kept          ? "kept"
                      : s.result == Result::no_links    ? "no tail or curve"
                      : s.result == Result::taller      ? "taller"
                      : s.result == Result::not_closer  ? "rows not closer"
                      : s.result == Result::more_faults ? "more faults"
                      : s.result == Result::more_labels ? "more labels over one another"
                                                        : "not tried";
    std::printf("%s: soft rows %s: links %zu (joined again %zu), step %d, rows %d / %d, energy %.2f / %.2f, %s seed, %zu block moves, "
                "faults %zu %zu %zu / %zu %zu %zu, labels %zu / %zu; last pass %d\n",
                name.c_str(), why, s.links, s.rejoined, s.step, s.rows, s.rows_whole, s.energy, s.energy_whole, s.from_top ? "top" : "bottom",
                s.block_moves, s.extra, s.bad, s.overlaps, s.extra_whole, s.bad_whole, s.overlaps_whole, s.labels, s.labels_whole, r.last_pass);
    for (const auto& o : s.overlap_places) std::printf("%s:   its overlap %s\n", name.c_str(), o.c_str());
    for (const auto& o : r.overlap_places) std::printf("%s:   overlap %s\n", name.c_str(), o.c_str());
    using GapResult = diagram::Report::PlatformGaps::Result;
    const auto said = [](const diagram::Report::PlatformGaps& g) {
        return g.result == GapResult::kept           ? "kept"
               : g.result == GapResult::more_faults  ? "not kept: more faults"
               : g.result == GapResult::more_labels  ? "not kept: more labels over one another"
               : g.result == GapResult::lengths_lost ? "not kept: the tracks' lengths lost"
               : g.result == GapResult::no_closer    ? "not kept: no island closer"
                                                     : "no block to move";
    };
    const auto& g = r.platform_gaps;
    if (g.wide > 0)
        std::printf("%s: platforms' gaps over two rows %zu, blocks moved a row %zu, left %zu, %s\n", name.c_str(), g.wide, g.moves, g.left, said(g));
    const auto& ig = r.island_gaps;
    if (ig.wide > 0)
        std::printf("%s: islands' gaps over one row %zu, blocks moved a row %zu, left %zu, %s\n", name.c_str(), ig.wide, ig.moves, ig.left, said(ig));
}

// A platform's bar beside a level piece of its track (dispatchers 2026-12-24, «сделаны криво»):
// wholly on one side of the line, no other level line between them over their common columns, its
// near edge within 2.5 rows (diagram::platform_margin off it: a side bar's, an island's in a gap of one
// row; 0.72 off it: an island's in the middle of a gap of two).
// The side: +1 above the line, -1 below, 0 not beside.
int bar_beside(const diagram::Layout& l, const diagram::TrackPiece& t, const diagram::Platform& p) {
    const double y = t.a.y;
    const double lo = std::min(p.a.y, p.b.y), hi = std::max(p.a.y, p.b.y);
    const double x0 = std::max(std::min(t.a.x, t.b.x), std::min(p.a.x, p.b.x));
    const double x1 = std::min(std::max(t.a.x, t.b.x), std::max(p.a.x, p.b.x));
    if (x1 <= x0 || std::abs(t.a.y - t.b.y) > 1e-9) return 0;
    const int side = lo >= y - 1e-9 ? +1 : hi <= y + 1e-9 ? -1 : 0;
    if (side == 0) return 0;
    const double near_edge = std::abs((side > 0 ? lo : hi) - y);
    if (near_edge > 2.5) return 0;
    for (const auto& o : l.tracks) {
        if (std::abs(o.a.y - o.b.y) > 1e-9 || std::max(o.a.x, o.b.x) <= x0 || std::min(o.a.x, o.b.x) >= x1) continue;
        const double d = (o.a.y - y) * side;
        if (d > 1e-9 && d < near_edge - 1e-9) return 0;
    }
    return side;
}

void kuban_consoles(const signalling::RouteTrack& track, const signalling::RouteStations& stations) {
    const auto console = [&](const char* name) -> std::optional<diagram::BuildResult> {
        const auto* st = stations.find(name);
        check(st != nullptr, std::string("Kuban: ") + name + " found");
        if (!st) return std::nullopt;
        return diagram::build(diagram::slice(track, *st), {}, diagram::console_spacing);
    };
    const auto same = [](const diagram::Point a, const diagram::Point b) { return std::abs(a.x - b.x) < 1e-6 && std::abs(a.y - b.y) < 1e-6; };
    // From a switch along one of its ways (toward its next corner), piece by piece, to the next
    // switch: its number, "" at an end, "?" where the line branches with no switch.
    const auto next_switch = [&](const diagram::Layout& l, const diagram::Point from, const diagram::Point toward) -> std::string {
        const double dx = toward.x - from.x, dy = toward.y - from.y, dl = std::hypot(dx, dy);
        if (dl < 1e-9) return "?";
        std::size_t piece = l.tracks.size();
        for (std::size_t i = 0; i < l.tracks.size() && piece == l.tracks.size(); ++i) {
            const auto& t = l.tracks[i];
            const auto far = same(t.a, from) ? t.b : same(t.b, from) ? t.a : from;
            const double fx = far.x - from.x, fy = far.y - from.y, fl = std::hypot(fx, fy);
            if (fl > 1e-9 && std::abs(fx / fl - dx / dl) < 1e-6 && std::abs(fy / fl - dy / dl) < 1e-6) piece = i;
        }
        diagram::Point at = from;
        for (int steps = 0; piece < l.tracks.size() && steps < 1000; ++steps) {
            const auto& t = l.tracks[piece];
            at = same(t.a, at) ? t.b : t.a;
            if (const auto* sw = l.switch_at(at)) return sw->number;
            std::size_t next = l.tracks.size(), count = 0;
            for (std::size_t i = 0; i < l.tracks.size(); ++i)
                if (i != piece && (same(l.tracks[i].a, at) || same(l.tracks[i].b, at))) {
                    next = i;
                    ++count;
                }
            if (count == 0) return "";
            if (count > 1) return "?";
            piece = next;
        }
        return "?";
    };
    // A section's drawn length along x (its pieces' extent).
    const auto drawn = [](const diagram::Layout& l, const std::string& section) {
        double lo = 1e300, hi = -1e300;
        for (const auto& t : l.tracks)
            if (t.section == section) {
                lo = std::min({lo, t.a.x, t.b.x});
                hi = std::max({hi, t.a.x, t.b.x});
            }
        return hi > lo ? hi - lo : 0.0;
    };
    if (const auto o = console("Ведмидивка")) {
        const auto& l = o->layout;
        const auto* s28 = l.find_switch("28");
        check(s28 != nullptr, "Ведмидивка: switch 28");
        if (s28) {
            const auto minus = next_switch(l, s28->at, s28->minus), plus = next_switch(l, s28->at, s28->plus);
            std::printf("Ведмидивка: switch 28's minus leads to %s, its plus to %s\n", minus.c_str(), plus.c_str());
            check(minus == "32", "Ведмидивка: track 12 leaves switch 28 by its minus, through 32 (" + minus + ")");
            check(plus == "34", "Ведмидивка: switch 28's plus leads to 34 (" + plus + ")");
        }
        check(o->report.extra_crossings == 0 && o->report.bad_switches == 0, "Ведмидивка: no extra crossing, no bad switch (" +
                                                                                  std::to_string(o->report.extra_crossings) + ", " +
                                                                                  std::to_string(o->report.bad_switches) + ")");
    }
    if (const auto o = console("Староминская-Тимашевская")) {
        const auto& l = o->layout;
        const auto* s47 = l.find_switch("47");
        const auto* s49 = l.find_switch("49");
        const auto* s53 = l.find_switch("53");
        check(s47 && s49 && s53, "Староминская-Тимашевская: switches 47, 49, 53");
        if (s47 && s49 && s53) {
            std::printf("Староминская-Тимашевская: 47 at (%.1f, %.1f), 49 at (%.1f, %.1f), 53 at (%.1f, %.1f)\n", s47->at.x, s47->at.y, s49->at.x,
                        s49->at.y, s53->at.x, s53->at.y);
            check(s49->at.y == s53->at.y && std::abs(s47->at.y - s49->at.y) <= 2.0 && std::abs(s53->at.x - s47->at.x) <= 8.0,
                  "Староминская-Тимашевская: 47, 49, 53 (90 m on site) together, 49 and 53 on one row");
        }
        // 2Д leaves 47 on the side of the station's tracks, the branches of 49 and 53 on the other:
        // no piece of it crosses another line (testers 2026-12-21: «2Д пересекает пути, которые
        // отходят от 49СП, 53СП»).
        std::size_t crossed = 0;
        const auto side = [](const diagram::Point a, const diagram::Point b, const diagram::Point c) {
            const double o = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            return o > 1e-9 ? 1 : o < -1e-9 ? -1 : 0;
        };
        for (const auto& t : l.tracks) {
            if (t.section != "2ДП") continue;
            for (const auto& u : l.tracks)
                if (u.section != "2ДП" && side(t.a, t.b, u.a) * side(t.a, t.b, u.b) < 0 && side(u.a, u.b, t.a) * side(u.a, u.b, t.b) < 0) {
                    std::printf("Староминская-Тимашевская: 2Д crosses %s\n", u.section.c_str());
                    ++crossed;
                }
        }
        check(crossed == 0, "Староминская-Тимашевская: 2Д crosses no other line (" + std::to_string(crossed) + ")");
        const double t8 = drawn(l, "8П"), t9 = drawn(l, "9П"), t10 = drawn(l, "10П");
        std::printf("Староминская-Тимашевская: tracks 8, 9, 10 drawn %.1f, %.1f, %.1f columns\n", t8, t9, t10);
        check(t8 > 0.0 && t9 >= 0.4 * t8 && t10 >= 0.4 * t8, "Староминская-Тимашевская: tracks 9 and 10 (780, 740 m) not pulled short beside 8 (1081 m)");
        check(o->report.overlaps == 0 && o->report.bad_switches == 0 && o->report.extra_crossings == 0,
              "Староминская-Тимашевская: no overlap, no bad switch, no extra crossing (" + std::to_string(o->report.extra_crossings) + ")");
        // 140 columns since 2026-12-24 (its tracks at the station's scale; 113 before).
        check(o->report.columns <= 140, "Староминская-Тимашевская: within 140 columns (" + std::to_string(o->report.columns) + ")");
    }
    if (const auto o = console("Титаровка")) {
        const auto& l = o->layout;
        const auto* s8 = l.find_switch("8");
        const auto* s9 = l.find_switch("9");
        const auto* s11 = l.find_switch("11");
        const auto* s12 = l.find_switch("12");
        const auto* s22 = l.find_switch("22");
        check(s8 && s9 && s11 && s12 && s22, "Титаровка: switches 8, 9, 11, 12, 22");
        if (s8 && s9 && s11 && s12 && s22) {
            const double four = s8->at.x - s11->at.x, one = s12->at.x - s9->at.x;
            std::printf("Титаровка: track 4 (11-8) %.1f columns, track I (9-12) %.1f\n", four, one);
            check(four >= 0.8 * one, "Титаровка: track 4 drawn about as long as I beside it (" + std::to_string(four) + ", " + std::to_string(one) + ")");
            check(s8->at.x >= s22->at.x, "Титаровка: switch 8 past 22, as on site");
        }
        check(o->report.extra_crossings == 0 && o->report.bad_switches == 0 && o->report.overlaps == 0, "Титаровка: a clean drawing");
    }
    // A stretch goes on past its cut on the cut's row (testers 2026-12-22: Краснодар-2's dead end
    // 19-27, 50 m off main track I past its «ЧД», drawn on I's row right after the stretch's
    // arrows): no level piece of 19, 21 or 27 on a stretch's row within 6 columns of its arrows.
    // They and 17 are access tracks off switch 22 (testers, from the ТРА's station plans: such
    // tracks have nothing to do with the entry signals): drawn by their switch, before «ЧД», 19
    // and 21 (350 m) as long as tracks.
    if (const auto o = console("Краснодар-2")) {
        const auto& l = o->layout;
        double chd = 1e300;
        for (const auto& t : l.tracks)
            if (t.section == "ЧД-1") chd = std::min({chd, t.a.x, t.b.x});
        std::size_t pieces = 0, on_row = 0;
        double far = -1e300, len19 = 0.0, len21 = 0.0;
        for (const auto& u : l.tracks) {
            if (u.section != "17П" && u.section != "19П" && u.section != "21П" && u.section != "27П") continue;
            far = std::max({far, u.a.x, u.b.x});
            if (u.section == "17П") continue;
            ++pieces;
            if (std::abs(u.a.y - u.b.y) > 1e-9) continue;
            if (u.section == "19П") len19 += std::abs(u.b.x - u.a.x);
            if (u.section == "21П") len21 += std::abs(u.b.x - u.a.x);
            for (const auto& t : l.tracks)
                if (t.stretch_dir != 0 && std::abs(t.a.y - u.a.y) < 1e-9 &&
                    std::max(std::min(t.a.x, t.b.x) - std::max(u.a.x, u.b.x), std::min(u.a.x, u.b.x) - std::max(t.a.x, t.b.x)) < 6.0)
                    ++on_row; // right after a stretch's arrows, as if the line went on
        }
        std::printf("Краснодар-2: 19, 21, 27: %zu pieces, %zu on a stretch's row; 17-27 end %.1f columns from «ЧД»; 19 %.1f, 21 %.1f "
                    "columns\n",
                    pieces, on_row, far - chd, len19, len21);
        check(pieces >= 3 && chd < 1e300, "Краснодар-2: tracks 19, 21, 27 and «ЧД»'s stretch drawn");
        check(on_row == 0, "Краснодар-2: 19, 21, 27 off the stretches' rows (" + std::to_string(on_row) + ")");
        check(far < chd - 1.0, "Краснодар-2: the access tracks 17-27 drawn by their switch, before «ЧД»");
        check(len19 >= 3.0 && len21 >= 3.0, "Краснодар-2: 19 and 21 drawn as long as 350 m tracks");
        check(o->report.extra_crossings == 0 && o->report.bad_switches == 0 && o->report.overlaps == 0, "Краснодар-2: a clean drawing");
    }
    // The platforms (testers 2026-12-21: «платформа для карликов», «п.6, п.4» «дичь»): by each
    // named track a bar beside its line (bar_beside), along it, no text when the name only says the
    // station and the track; an island in the middle of the gap between its two tracks; read back
    // from the layout's file.
    for (const auto& [name, wanted] : {std::pair<const char*, std::vector<std::string>>{"Тимашевская-1", {"I", "II", "4", "5", "7", "9"}},
                                       std::pair<const char*, std::vector<std::string>>{"Деревянковка", {"I", "II", "3"}},
                                       std::pair<const char*, std::vector<std::string>>{"Староминская-Тимашевская", {"I", "II", "IV", "3", "5"}}}) {
        const auto o = console(name);
        if (!o) continue;
        const auto back = diagram::parse_layout(diagram::write_layout(o->layout, &o->source));
        check(back.ok(), std::string(name) + ": its layout reads back: " + back.error);
        const auto& platforms = back.ok() ? back.layout->platforms : o->layout.platforms;
        for (const auto& p : platforms) {
            const double lo = std::min(p.a.y, p.b.y), hi = std::max(p.a.y, p.b.y);
            check(p.text.empty(), std::string(name) + ": no «п.N» text on a platform (" + p.text + ")");
            check(hi - lo >= 0.2, std::string(name) + ": a platform's bar seen (" + std::to_string(hi - lo) + " of a row)");
        }
        for (const auto& number : wanted) {
            bool found = false;
            for (const auto& t : o->layout.tracks) {
                if (t.section != number + "П" || std::abs(t.a.y - t.b.y) > 1e-9) continue;
                for (const auto& p : platforms)
                    if (bar_beside(o->layout, t, p) != 0) found = true;
            }
            check(found, std::string(name) + ": a platform beside track " + number);
        }
    }
    // Its length: the platform's metres on its track's own columns per metre (Тимашевская-1's п.5),
    // where they are on the track: the bars beside the track there cover it (an island's bar is
    // longer, one line for both its tracks' platforms, dispatchers 2026-12-24).
    if (const auto* st = stations.find("Тимашевская-1")) {
        const auto sl = diagram::slice(track, *st);
        const auto built = diagram::build(sl, {}, diagram::console_spacing);
        const Slice::Platform* p5 = nullptr;
        for (const auto& p : sl.platforms)
            if (p.text.size() >= 4 && p.text.substr(p.text.size() - 4) == "п.5") p5 = &p;
        check(p5 && p5->spans.size() == 1, "Тимашевская-1: platform п.5 in the slice, one stretch");
        if (p5 && p5->spans.size() == 1) {
            const auto& span = p5->spans.front();
            for (std::size_t i = 0; i < built.layout.tracks.size() && i < built.source.pieces.size(); ++i) {
                const auto& t = built.layout.tracks[i];
                const auto& src = built.source.pieces[i];
                if (t.section != "5П" || src.tdb != span.tdb || std::abs(t.a.y - t.b.y) > 1e-9) continue;
                const double metres = std::abs(src.to - src.from), columns = std::abs(t.b.x - t.a.x);
                const double want = (span.to - span.from) * columns / metres;
                // Where on the piece: its a end at src.from, its b end at src.to.
                const auto x_at = [&](const double m) { return t.a.x + (m - src.from) / (src.to - src.from) * (t.b.x - t.a.x); };
                const double lo = std::max(std::min(t.a.x, t.b.x), std::min(x_at(span.from), x_at(span.to)));
                const double hi = std::min(std::max(t.a.x, t.b.x), std::max(x_at(span.from), x_at(span.to)));
                std::vector<std::pair<double, double>> beside;
                for (const auto& p : built.layout.platforms)
                    if (bar_beside(built.layout, t, p) != 0) beside.emplace_back(std::min(p.a.x, p.b.x), std::max(p.a.x, p.b.x));
                std::sort(beside.begin(), beside.end());
                double covered = 0.0, at = lo;
                for (const auto& [b0, b1] : beside) {
                    const double c0 = std::max(at, b0), c1 = std::min(hi, b1);
                    if (c1 > c0) covered += c1 - c0;
                    at = std::max(at, b1);
                }
                std::printf("Тимашевская-1: п.5 %.0f m of track 5's %.0f m (5П), %.2f of its %.0f columns (on its scale %.2f, at %.2f-%.2f) "
                            "covered by bars beside it\n",
                            span.to - span.from, metres, covered, columns, want, lo, hi);
                check(covered >= (hi - lo) - 0.05 && std::abs((hi - lo) - want) < 0.05,
                      "Тимашевская-1: п.5 drawn its length on track 5's scale (" + std::to_string(covered) + ", " + std::to_string(want) + ")");
            }
        }
    }
    // No line under a platform's bar (testers 2026-12-21: the bars covered the numbers of tracks
    // I, 4 and 9 at Тимашевская-1 and ran into М13). Texts and signals may stand over a bar: the
    // drawing gives them a backing (dispatchers 2026-12-24: «платформы короткие», cut around them
    // a bar kept 40-60 % of its platform). Each platform drawn (diagram::check_platforms): beside
    // its track's level pieces on the side the ground puts it, platform_margin of a row off the
    // line, at least 0.75 of its metres on those pieces' own columns per metre.
    const auto bars_clear = [&](const std::string& name, const Slice& sl, const diagram::BuildResult& built) {
        const auto& l = built.layout;
        diagram::LabelView view;
        view.xscale = l.xscale;
        view.yscale = l.yscale;
        view.width = (l.view[2] - l.view[0]) * l.xscale * l.unit;
        view.height = (l.view[3] - l.view[1]) * l.yscale * l.unit;
        view.switch_numbers = true;
        const auto count = diagram::count_labels(l, view);
        std::size_t under = 0, over_texts = 0;
        for (const auto& p : l.platforms) {
            const double x0 = std::min(p.a.x, p.b.x), x1 = std::max(p.a.x, p.b.x), y0 = std::min(p.a.y, p.b.y), y1 = std::max(p.a.y, p.b.y);
            for (const auto& b : count.boxes)
                if (b[2] > x0 && b[0] < x1 && b[3] > y0 && b[1] < y1) ++over_texts;
            for (const auto& t : l.tracks) {
                const bool level = std::abs(t.a.y - t.b.y) < 1e-9;
                const double tx0 = std::min(t.a.x, t.b.x), tx1 = std::max(t.a.x, t.b.x);
                if (level && t.a.y > y0 && t.a.y < y1 && tx1 > x0 && tx0 < x1) ++under;
                if (!level && std::max(t.a.y, t.b.y) > y0 && std::min(t.a.y, t.b.y) < y1) {
                    const double ta = std::clamp((y0 - t.a.y) / (t.b.y - t.a.y), 0.0, 1.0), tb = std::clamp((y1 - t.a.y) / (t.b.y - t.a.y), 0.0, 1.0);
                    const double xa = t.a.x + (t.b.x - t.a.x) * ta, xb = t.a.x + (t.b.x - t.a.x) * tb;
                    if (std::max(xa, xb) > x0 && std::min(xa, xb) < x1) ++under;
                }
            }
        }
        check(under == 0, name + ": no line under a platform's bar (" + std::to_string(under) + ")");
        // A side platform's bar platform_bar thick, an island's island_bar thick whatever its gap, no
        // bar nearer a line than platform_margin (dispatchers 2026-12-24, «сделаны криво»: three
        // thicknesses, bars over the next track; testers 2026-12-24: «слишком широкие платформы
        // получились посередине, сделай их более узкими»: the islands filling a gap of two rows).
        std::size_t odd = 0, touching = 0;
        const double m = diagram::platform_margin;
        for (const auto& p : l.platforms) {
            const double x0 = std::min(p.a.x, p.b.x), x1 = std::max(p.a.x, p.b.x), y0 = std::min(p.a.y, p.b.y), y1 = std::max(p.a.y, p.b.y);
            const double h = y1 - y0;
            if (std::abs(h - diagram::platform_bar) > 0.01 && std::abs(h - diagram::island_bar) > 0.01) ++odd;
            for (const auto& t : l.tracks) {
                if (std::abs(t.a.y - t.b.y) > 1e-9 || std::max(t.a.x, t.b.x) <= x0 || std::min(t.a.x, t.b.x) >= x1) continue;
                const double d = t.a.y >= y1 ? t.a.y - y1 : t.a.y <= y0 ? y0 - t.a.y : 0.0;
                if (d < m - 1e-6) ++touching;
            }
        }
        check(odd == 0, name + ": every platform's bar a side one's or an island's, narrow (" + std::to_string(odd) + " not)");
        check(touching == 0, name + ": no platform's bar nearer a line than the margin (" + std::to_string(touching) + ")");
        for (const auto& c : diagram::check_platforms(sl, built)) {
            const auto& P = sl.platforms[c.platform];
            std::printf("%s: %s %.2f columns of %.2f drawn, %s\n", name.c_str(), P.text.c_str(), c.drawn, c.want, diagram::to_string(c.fault));
            check(c.fault == diagram::PlatformCheck::Fault::none, name + ": " + P.text + " drawn on its side by its line, its length (" +
                                                                      diagram::to_string(c.fault) + ", " + std::to_string(c.drawn) + " of " +
                                                                      std::to_string(c.want) + " columns)");
        }
        std::printf("%s: %zu texts and signals over platforms' bars\n", name.c_str(), over_texts);
    };
    std::size_t with_platforms = 0;
    for (const auto& st : stations.stations) {
        const auto sl = diagram::slice(track, st);
        if (sl.edges.empty() || sl.platforms.empty()) continue;
        const auto built = diagram::build(sl, {}, diagram::console_spacing);
        if (!built.layout.platforms.empty()) ++with_platforms;
        bars_clear(st.name, sl, built);
        if (st.name == "Краснодар-1") {
            // Each platform on its side on the ground (dispatchers 2026-12-24, «сделаны криво»: 1А
            // and 1Б toward 2, 4А toward 3, an island over 5 and 6, 5 m apart): 1 on its outer side
            // (above), 2 and 3 an island (2's below, 3's above), 4 and 5 one (4's below, 5's above),
            // 6 toward 7 (below): the odd ones' bars above their line, the even ones' below.
            for (const auto& P : sl.platforms) {
                if (P.track < 0 || static_cast<std::size_t>(P.track) >= sl.tracks.size()) continue;
                const std::string& number = sl.tracks[static_cast<std::size_t>(P.track)].number;
                if (number.empty() || number[0] < '1' || number[0] > '6') continue;
                const int want = (number[0] - '0') % 2 == 1 ? +1 : -1;
                int seen = 0;
                for (const auto& t : built.layout.tracks) {
                    if (t.section != number + "П") continue;
                    for (const auto& p : built.layout.platforms)
                        if (const int side = bar_beside(built.layout, t, p); side != 0) seen = side;
                }
                std::printf("Краснодар-1: %s (track %s) drawn %s its line\n", P.text.c_str(), number.c_str(),
                            seen > 0 ? "above" : seen < 0 ? "below" : "not beside");
                check(seen == want, "Краснодар-1: " + P.text + " on its side on the ground (" + std::to_string(seen) + ", " + std::to_string(want) + ")");
            }
            // One island, one line (dispatchers 2026-12-24: 2А's and 3Б's bars at two heights over
            // each other, 4А's, 4Б-5Б's and 5А's at three, floating in empty rows): every bar under
            // 2 or over 3 (under 4 or over 5) beside them on one line, in the middle between them,
            // island_bar thick (testers 2026-12-24: «слишком широкие платформы получились
            // посередине, сделай их более узкими»): platform_margin off each line in a gap of one row.
            const auto is_track = [](const std::string& section, const char digit) {
                if (section.empty() || section[0] != digit) return false; // «2П», «2АП», «2БП»
                const std::string rest = section.substr(1);
                return rest == "П" || rest == "АП" || rest == "БП";
            };
            for (const auto& [upper, lower] : {std::pair{'2', '3'}, std::pair{'4', '5'}}) {
                std::vector<double> centres;
                std::size_t off_middle = 0, off_lines = 0;
                double apart = 0.0; // the most rows between the two lines beside one bar
                double low_edge = 0.0, high_edge = 0.0;
                for (const auto& p : built.layout.platforms) {
                    const double c = (p.a.y + p.b.y) / 2;
                    double above = 1e300, below = -1e300;
                    bool by_upper = false, by_lower = false;
                    for (const auto& t : built.layout.tracks) {
                        if (std::abs(t.a.y - t.b.y) > 1e-9) continue;
                        const bool u = is_track(t.section, upper), d = is_track(t.section, lower);
                        if (!u && !d) continue;
                        const int side = bar_beside(built.layout, t, p);
                        if (u && side < 0) {
                            by_upper = true;
                            above = std::min(above, t.a.y);
                        }
                        if (d && side > 0) {
                            by_lower = true;
                            below = std::max(below, t.a.y);
                        }
                    }
                    if (!by_upper && !by_lower) continue;
                    centres.push_back(c);
                    if (by_upper && by_lower && std::abs((above - c) - (c - below)) > 0.01) ++off_middle;
                    if (by_upper && by_lower) apart = std::max(apart, above - below);
                    const double y0 = std::min(p.a.y, p.b.y), y1 = std::max(p.a.y, p.b.y);
                    if (by_upper && by_lower && std::abs(y1 - y0 - diagram::island_bar) > 0.01) ++off_lines;
                    if (by_upper && by_lower) {
                        low_edge = y0;
                        high_edge = y1;
                    }
                }
                bool one_line = !centres.empty();
                for (const double c : centres) one_line = one_line && std::abs(c - centres.front()) < 0.01;
                std::printf("Краснодар-1: %zu bars between %c and %c, at %.2f (%.2f-%.2f), %s, %zu off the middle, %zu not island_bar thick, the lines "
                            "%.0f rows apart\n",
                            centres.size(), upper, lower, centres.empty() ? 0.0 : centres.front(), low_edge, high_edge, one_line ? "one line" : "not one line",
                            off_middle, off_lines, apart);
                check(one_line && off_middle == 0, std::string("Краснодар-1: the island between ") + upper + " and " + lower + " one line in the middle");
                check(off_lines == 0, std::string("Краснодар-1: the island between ") + upper + " and " + lower + " a narrow bar, island_bar thick");
                // Two rows high at most (dispatchers 2026-12-24, «между 2 и 3 путём междупутье всё ещё
                // большое»: 2 and 3 were three rows apart; rows.cpp, close_platform_gaps).
                check(apart <= 2.0 + 1e-9, std::string("Краснодар-1: the island between ") + upper + " and " + lower + " two rows high at most (" +
                                               std::to_string(apart) + ")");
            }
        }
    }
    std::printf("Kuban: %zu stations with platforms on their consoles\n", with_platforms);
    check(with_platforms >= 8, "Kuban: platforms on 8 stations' consoles or more (" + std::to_string(with_platforms) + ")");
    // A stop's platforms in a station's area are no station's (diagram::stop_platform): no «о.п.
    // МЖК» on Краснодар-1's console, no «о.п. ЗИП» on Краснодар-2's.
    for (const char* name : {"Краснодар-1", "Краснодар-2"})
        if (const auto* st = stations.find(name)) {
            const auto sl = diagram::slice(track, *st);
            for (const auto& p : sl.platforms) check(p.text.rfind("о.п.", 0) != 0, std::string(name) + ": no stop's platform on its console (" + p.text + ")");
        }
}

// The platforms of a route whose tracks the route database names, not the platforms
// (Kievskij_hod: «Внуково 3 путь», «Москва-Пасс-Киевская 19 путь»; dispatchers 2026-12-24,
// «проверь платформы везде»): a station's platforms are the ones in its area, whatever their
// names (diagram::slice), each drawn on its side by its line (diagram::check_platforms); no
// stop's among them.
void kievskij_platforms(core::Vfs& vfs) {
    const auto route = core::VirtualPath::parse("ROUTES/Kievskij_hod_RTS");
    std::string error;
    const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
    if (!network) {
        std::printf("Kievskij_hod_RTS: not in this game folder, skipped (%s)\n", error.c_str());
        return;
    }
    const auto database = formats::load_route_database(vfs, *route);
    const auto track = signalling::route_track(*network, database);
    const auto stations = signalling::derive_stations(track, *network, database);
    const std::pair<const char*, std::size_t> least[] = {{"Москва-Пасс-Киевская", 15}, {"Внуково", 3}, {"Брянск-Орловский", 10}};
    for (const auto& [name, count] : least) {
        const auto* st = stations.find(name);
        check(st != nullptr, std::string("Kievskij_hod: ") + name + " is a station");
        if (!st) continue;
        const auto sl = diagram::slice(track, *st);
        std::size_t own = 0, on_tracks = 0;
        for (const auto& p : sl.platforms) {
            if (p.text.rfind(name, 0) == 0) ++own;
            if (p.track >= 0) ++on_tracks;
        }
        std::printf("Kievskij_hod %s: %zu platforms on its console, %zu named after it, %zu on its tracks\n", name, sl.platforms.size(), own, on_tracks);
        check(own >= count, std::string("Kievskij_hod ") + name + ": its platforms on its console (" + std::to_string(own) + ", " + std::to_string(count) +
                                " at least)");
        const auto built = diagram::build(sl, {}, diagram::console_spacing);
        for (const auto& c : diagram::check_platforms(sl, built))
            check(c.fault == diagram::PlatformCheck::Fault::none, std::string("Kievskij_hod ") + name + ": «" + sl.platforms[c.platform].text +
                                                                      "» drawn on its side by its line (" + diagram::to_string(c.fault) + ")");
    }
    for (const auto& st : stations.stations) {
        const auto sl = diagram::slice(track, st);
        for (const auto& p : sl.platforms) {
            const auto& m = track.marks[p.mark];
            check(!diagram::stop_platform(m.station, m.text), "Kievskij_hod " + st.name + ": no stop's platform on its console (" + p.text + ")");
        }
    }
}

void content(const std::string& root) {
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    vfs.build_index();
    std::size_t laid_out = 0, empty = 0;
    for (const char* name : {"Kuban_RTS", "Uspensk_RTS"}) {
        const auto route = core::VirtualPath::parse(std::string("ROUTES/") + name);
        std::string error;
        const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
        if (!network) {
            std::printf("%s: not in this game folder, skipped (%s)\n", name, error.c_str());
            continue;
        }
        const auto database = formats::load_route_database(vfs, *route);
        const auto track = signalling::route_track(*network, database);
        const auto stations = signalling::derive_stations(track, *network, database);
        check(!stations.stations.empty(), std::string(name) + ": stations found");
        for (const auto& st : stations.stations) {
            try {
                const auto sl = diagram::slice(track, st);
                if (sl.edges.empty()) {
                    ++empty; // a block post or a border with no track of its own
                    continue;
                }
                const auto built = diagram::build(sl);
                check(built.report.switches_placed == built.report.switches && !built.layout.tracks.empty(),
                      std::string(name) + " " + st.name + ": laid out with every switch");
                const auto back = diagram::parse_layout(diagram::write_layout(built.layout, &built.source));
                check(back.ok(), std::string(name) + " " + st.name + ": its layout reads back: " + back.error);
                // Kuban's stations: no switch whose two ways leave it the same way.
                if (std::string(name) == "Kuban_RTS")
                    check(built.report.bad_switches == 0,
                          std::string(name) + " " + st.name + ": no bad switch (" + std::to_string(built.report.bad_switches) + ")");
                ++laid_out;
            } catch (const std::exception& e) {
                check(false, std::string(name) + " " + st.name + ": " + e.what());
            }
        }
        if (std::string(name) == "Uspensk_RTS") uspensk_consoles(track, stations);
        if (std::string(name) != "Kuban_RTS") continue;
        kuban_consoles(track, stations);
        {
            // The consoles' layouts of the whole route (signalling/route/route_line.cpp builds them so).
            std::size_t labels = 0, clashes = 0, gaps = 0, gaps_before = 0;
            double gap_metres = 0.0, gap_metres_before = 0.0;
            for (const auto& st : stations.stations) {
                const auto sl = diagram::slice(track, st);
                if (sl.edges.empty()) continue;
                const auto built = diagram::build(sl, {}, diagram::console_spacing);
                const auto& r = built.report;
                print_soft_rows(st.name + ", a console's layout", r);
                check(r.switches_placed == r.switches && r.signals_placed == r.signals && r.bad_switches == 0,
                      "Kuban " + st.name + ", a console's layout: every switch and signal placed");
                labels += r.whole.labels;
                clashes += r.whole.overlaps;
                const auto wide = diagram::spacing_gaps(sl, built.layout, built.source);
                gaps += wide.size();
                gaps_before += r.near_gaps.wide;
                gap_metres_before += r.near_gaps.metres;
                for (const auto& g : wide) gap_metres += g.metres;
                if (st.name == "Краснодар-1") {
                    // Its throat (testers 2026-12-25): 2 past switch 34 and 1 past 38 stand side by
                    // side to the next switches, no platform between them; a row apart, not two.
                    const auto* s34 = built.layout.find_switch("34");
                    const auto* s38 = built.layout.find_switch("38");
                    check(s34 && s38, "Краснодар-1: switches 34 and 38 drawn");
                    if (s34 && s38)
                        for (const auto& g : wide) {
                            const bool theirs = g.x1 > std::min(s34->at.x, s38->at.x) && ((g.upper == "2" && g.lower == "1") || (g.upper == "1" && g.lower == "2"));
                            check(!theirs, "Краснодар-1: no empty row between 2 and 1 in the throat past 34 and 38");
                        }
                    if (s34 && s38) std::printf("Краснодар-1: switch 34 at %.1f, %.0f, switch 38 at %.1f, %.0f\n", s34->at.x, s34->at.y, s38->at.x, s38->at.y);
                    check(s34 && s38 && std::abs(s34->at.y - s38->at.y) == 1.0, "Краснодар-1: switches 34 and 38 on rows side by side");
                }
                if (st.name == "Брюховецкая") {
                    // The testers' first real station («каша из стрелок и светофоров»).
                    check(r.whole.overlaps == 0 && r.whole.over_lamps == 0 && r.dropped_constraints == 0,
                          "Брюховецкая: no label over another, no constraint dropped (" + std::to_string(r.whole.overlaps) + ", " +
                              std::to_string(r.dropped_constraints) + ")");
                    const double width = (built.layout.view[2] - built.layout.view[0]) * built.layout.xscale * built.layout.unit;
                    check(width <= 1480.0, "Брюховецкая: fits the console's window on a 1920 px screen at its unit (" + std::to_string(width) + " px)");
                }
            }
            std::printf("Kuban, the consoles' layouts: %zu labels, %zu overlapping pairs at their unit\n", labels, clashes);
            std::printf("Kuban, the consoles' layouts: empty rows between near neighbours %zu (%.0f m), %zu (%.0f m) before the last step\n", gaps, gap_metres,
                        gaps_before, gap_metres_before);
            check(gap_metres <= 2500.0 && gap_metres < gap_metres_before,
                  "Kuban, the consoles' layouts: empty rows between near neighbours over 2.5 km at most (" + std::to_string(gap_metres) + " m)");
            check(clashes <= 6, "Kuban, the consoles' layouts: labels overlap in 6 pairs at most on the whole route (" + std::to_string(clashes) + ")");
        }
        const auto* k1 = stations.find("Краснодар-1");
        check(k1 != nullptr, "Kuban: Краснодар-1 found");
        if (!k1) continue;
        const auto sl = diagram::slice(track, *k1);
        const auto built = diagram::build(sl);
        const auto& r = built.report;
        std::printf("Краснодар-1: %d x %d, %.1f ms, switches %zu/%zu, tracks %zu/%zu, crossings real %zu kept %zu extra %zu, labels %zu/%zu\n", r.columns,
                    r.rows, r.milliseconds, r.switches_placed, r.switches, r.tracks_placed, r.tracks, r.real_crossings, r.kept_crossings,
                    r.extra_crossings, r.whole.overlaps, r.whole.labels);
        check(r.switches_placed == r.switches && r.switches >= 140, "Краснодар-1: every switch placed");
        check(r.tracks_placed == r.tracks && r.tracks >= 70, "Краснодар-1: every track placed");
        check(r.signals_placed == r.signals, "Краснодар-1: every named signal placed");
        check(r.real_crossings == 2 && r.kept_crossings == 2, "Краснодар-1: both real crossings kept");
        // Bounds of what the builder does now (the plan's aims: 8 extra,
        // 151 columns; see the stage's report): a regression guard. The
        // whole station is an overview (its labels hide by the zoom); the
        // labels' room is kept where the parks' views need it. Since
        // 2026-12-20 (the lines kept whole through their short pieces) no
        // extra crossing, for some more rows (44, were 34). Since 2026-12-24
        // every numbered track at the station's scale (180 columns, were 150:
        // the dispatchers' «лучше пусть станция не влезает, чем будет каша»),
        // and the rows tried two ways (a second layout where the lines may
        // step a row: 1.5 s, was 1 s).
        check(r.extra_crossings <= 4, "Краснодар-1: extra crossings within 4 (" + std::to_string(r.extra_crossings) + ")");
        check(r.bad_switches == 0, "Краснодар-1: no bad switch (" + std::to_string(r.bad_switches) + ")");
        // No row kept for a platform's bar (dispatchers 2026-12-24: the kept rows opened empty
        // bands; the bars use the gaps, the labels go to the lines' other sides): 46 again.
        check(r.rows <= 46, "Краснодар-1: within 46 rows (" + std::to_string(r.rows) + ")");
        check(r.columns <= 180, "Краснодар-1: within 180 columns (" + std::to_string(r.columns) + ")");
        check(r.milliseconds < 1500.0, "Краснодар-1: built within 1.5 s (" + std::to_string(r.milliseconds) + " ms)");
        check(r.whole.track_px / 1.117 >= 13.0 && r.whole.signal_px / 1.117 >= 13.0, "Краснодар-1: track numbers and signal names at 13 px or more");
        // A signal by the switch it guards (testers 2026-12-22: НМ8, 82 m from switch 117 beside НМ7
        // and НМ9, drawn in the middle of track 8). The labels' order came from the quick try, whose
        // track 8 was not yet drawn at its length: НМ8's name went before switch 41's and held it there.
        {
            double nm7 = -1e300, nm8 = 1e300, nm9 = -1e300;
            for (const auto& sig : built.layout.signals) {
                if (sig.name == "НМ7") nm7 = sig.at.x;
                if (sig.name == "НМ8") nm8 = sig.at.x;
                if (sig.name == "НМ9") nm9 = sig.at.x;
            }
            std::printf("Краснодар-1: НМ7 %.1f, НМ8 %.1f, НМ9 %.1f\n", nm7, nm8, nm9);
            check(std::abs(nm8 - nm7) <= 3.0 && std::abs(nm8 - nm9) <= 3.0, "Краснодар-1: НМ8 by switch 117, beside НМ7 and НМ9");
        }
        // The sorting park at the station's scale (dispatchers 2026-12-24: tracks 19-24, 330-710 m,
        // were drawn 1-2.5 columns beside 9-16's 13-22): each of 19-24 at least 0.7 of the median
        // columns per metre of 9-16 along its level line (0.17-0.61 of 1.27 before; 0.6-1.0 at
        // 0.75 of the station's scale, «можно чуть длиннее»; about 0.9-1.0 now).
        {
            const auto per_metre = [&](const std::string& number) {
                double metres = 0.0, level = 0.0;
                for (const auto& e : sl.edges)
                    for (const auto& p : e.parts)
                        if (p.track >= 0 && static_cast<std::size_t>(p.track) < sl.tracks.size() && sl.tracks[static_cast<std::size_t>(p.track)].number == number)
                            metres += p.to - p.from;
                for (const auto& t : built.layout.tracks)
                    if (t.section == number + "П" && std::abs(t.a.y - t.b.y) < 1e-9) level += std::abs(t.b.x - t.a.x);
                return metres > 0.0 ? level / metres : 0.0;
            };
            std::vector<double> park;
            for (int n = 9; n <= 16; ++n) park.push_back(per_metre(std::to_string(n)));
            std::sort(park.begin(), park.end());
            const double median = (park[3] + park[4]) / 2;
            for (int n = 19; n <= 24; ++n) {
                const double d = per_metre(std::to_string(n));
                std::printf("Краснодар-1: track %d %.2f columns per 100 m (9-16's median %.2f)\n", n, d * 100.0, median * 100.0);
                check(d >= 0.7 * median, "Краснодар-1: sorting track " + std::to_string(n) + " drawn at the station's scale (" + std::to_string(d * 100.0) +
                                             " columns per 100 m, 9-16 " + std::to_string(median * 100.0) + ")");
            }
        }
        // The rows of the main lines and the tracks beside them (dispatchers 2026-12-24, the
        // spacing between rows): printed for the checks by eye, each track's longest level piece.
        {
            print_soft_rows("Краснодар-1", built.report);
            // The labels moved off the platforms' bars (dispatchers 2026-12-24: not both of two
            // tracks one row apart into the gap between them; none adding an overlap in a view).
            std::string moved = "Краснодар-1: labels off the platforms' bars:";
            for (const auto& s : built.layout.signals)
                if (s.other_side) moved += " " + s.name;
            for (const auto& l : built.layout.track_labels)
                if (l.below) moved += " " + l.text;
            std::printf("%s\n", moved.c_str());
            std::string rows_line = "Краснодар-1: rows of 2, 1, 3, 4, 5Б, 28:";
            for (const char* number : {"2", "1", "3", "4", "5Б", "28"}) {
                double y = 0.0, longest = -1.0;
                for (const auto& t : built.layout.tracks)
                    if (t.section == std::string(number) + "П" && std::abs(t.a.y - t.b.y) < 1e-9 && std::abs(t.b.x - t.a.x) > longest) {
                        longest = std::abs(t.b.x - t.a.x);
                        y = t.a.y;
                    }
                rows_line += " " + std::to_string(y);
            }
            std::printf("%s\n", rows_line.c_str());
        }
        check(k1->parks.size() == 4, "Краснодар-1: four parks");
        for (const auto& park : k1->parks) {
            const auto view = diagram::park_view(built, sl, park);
            const auto count = diagram::count_labels(view, {});
            for (const auto& p : count.pairs) std::printf("Краснодар-1, %s: overlap %s\n", park.c_str(), p.c_str());
            check(count.overlaps == 0, "Краснодар-1, " + park + ": no labels overlap (" + std::to_string(count.overlaps) + ")");
            check(count.over_tracks == 0, "Краснодар-1, " + park + ": no neighbour's name across a track");
        }
    }
    std::printf("stations laid out %zu, with no track %zu\n", laid_out, empty);
    kievskij_platforms(vfs);
    {
        // A mark the author put on a stretch («Снятая К/С Лопухи», two
        // stretch tracks, no switch) is no station; no place with tracks
        // and no switch is one.
        const auto route = core::VirtualPath::parse("ROUTES/Chernyshevsk_RTS");
        std::string error;
        const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
        if (!network) {
            std::printf("Chernyshevsk_RTS: not in this game folder, skipped (%s)\n", error.c_str());
            return;
        }
        const auto database = formats::load_route_database(vfs, *route);
        const auto track = signalling::route_track(*network, database);
        const auto stations = signalling::derive_stations(track, *network, database);
        check(stations.find("Снятая К/С Лопухи") == nullptr, "Chernyshevsk: «Снятая К/С Лопухи» is no station");
        check(stations.find("Бёрш") != nullptr && stations.find("Чернышевск") != nullptr, "Chernyshevsk: Бёрш and Чернышевск still are");
        for (const auto& st : stations.stations) {
            if (st.tracks.empty()) continue;
            bool has_switch = false;
            for (const auto& a : st.area) {
                const auto& piece = track.pieces[a.piece];
                if ((a.from <= 0.01 && track.nodes[piece.a].junction) || (a.to >= piece.length - 0.01 && track.nodes[piece.b].junction)) has_switch = true;
            }
            check(has_switch, "Chernyshevsk " + st.name + ": a station with a switch");
        }
        std::printf("Chernyshevsk: %zu places\n", stations.stations.size());
    }
}

} // namespace

int main(const int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    tests::crash_note = [] { return " after check " + std::to_string(checks_done) + ": " + last_check; };
    tests::say_where_it_falls();
    ui::set_ui_language(ui::UiLanguage::russian);
    synthetic();
    if (argc > 1) content(argv[1]);
    if (failures) {
        std::fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    std::printf("diagram builder: ok\n");
    return 0;
}
