// The station diagram's builder (diagram/builder.hpp, stage 1a of
// docs/native-signalling-implementation.md): synthetic stations (through,
// junction, terminal, a hump's ladder) laid out with no crossing the track
// does not force and the main tracks I/II between the others; edits that
// stay true when the station is built again and one whose object is gone
// reported; the author's section names; a park's view with stubs to its
// neighbours; the layout read back by the consoles' reader.
//
// With a game folder (argv[1]): Краснодар-1 on Kuban laid out with no hand
// edits (every switch and track, both real crossings kept, no bad switch,
// its size, time and its parks' labels within bounds), and every station of
// Kuban and Uspensk (Kuban's with no bad switch).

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
#include <vector>

namespace {

using namespace openrts;
using diagram::SignalKind;
using diagram::Slice;

int failures = 0;

void check(const bool ok, const std::string& what) {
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

void synthetic() {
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
        if (std::string(name) != "Kuban_RTS") continue;
        {
            // The consoles' layouts of the whole route (signalling/route/route_line.cpp builds them so).
            std::size_t labels = 0, clashes = 0;
            for (const auto& st : stations.stations) {
                const auto sl = diagram::slice(track, st);
                if (sl.edges.empty()) continue;
                const auto built = diagram::build(sl, {}, diagram::console_spacing);
                const auto& r = built.report;
                check(r.switches_placed == r.switches && r.signals_placed == r.signals && r.bad_switches == 0,
                      "Kuban " + st.name + ", a console's layout: every switch and signal placed");
                labels += r.whole.labels;
                clashes += r.whole.overlaps;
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
        // labels' room is kept where the parks' views need it.
        check(r.extra_crossings <= 14, "Краснодар-1: extra crossings within 14 (" + std::to_string(r.extra_crossings) + ")");
        check(r.bad_switches == 0, "Краснодар-1: no bad switch (" + std::to_string(r.bad_switches) + ")");
        check(r.rows <= 35, "Краснодар-1: within 35 rows (" + std::to_string(r.rows) + ")");
        check(r.columns <= 170, "Краснодар-1: within 170 columns (" + std::to_string(r.columns) + ")");
        check(r.milliseconds < 1000.0, "Краснодар-1: built within a second (" + std::to_string(r.milliseconds) + " ms)");
        check(r.whole.track_px / 1.117 >= 13.0 && r.whole.signal_px / 1.117 >= 13.0, "Краснодар-1: track numbers and signal names at 13 px or more");
        check(k1->parks.size() == 4, "Краснодар-1: four parks");
        for (const auto& park : k1->parks) {
            const auto view = diagram::park_view(built, sl, park);
            const auto count = diagram::count_labels(view, {});
            check(count.overlaps == 0, "Краснодар-1, " + park + ": no labels overlap (" + std::to_string(count.overlaps) + ")");
            check(count.over_tracks == 0, "Краснодар-1, " + park + ": no neighbour's name across a track");
        }
    }
    std::printf("stations laid out %zu, with no track %zu\n", laid_out, empty);
}

} // namespace

int main(const int argc, char** argv) {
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
