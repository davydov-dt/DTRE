// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The builder's working state (builder.hpp), shared by its passes:
// slice.cpp (the graph, its orientation and s), rows.cpp, crossings.cpp,
// columns.cpp, labels.cpp, edits.cpp and build.cpp.

#include <openrts/diagram/builder.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace openrts::diagram::detail {

inline constexpr std::uint32_t none = 0xFFFFFFFFu;
// The console's scale at 100 %: px per column (dispatch's station window:
// 24 px at 200 %), the rows 1.22 columns apart.
inline constexpr double reference_unit = 12.0;
inline constexpr double reference_yscale = 1.22;
// The labels' room in a park's view: its text (21 px at about 36 px a
// column) takes about half the columns it takes at reference_unit.
inline constexpr double park_label_room = 0.55;
inline constexpr double stub_columns = 3.0; // a stretch's two arrows past the entry
inline constexpr double access_columns = 1.0; // a console's: an access track past the last thing on it, its name beside its end

struct Node {
    // turn: a place amid a track where the line goes back the way it came, both its edges on one side (slice.cpp).
    enum class Kind : std::uint8_t { switch_, end, cut, joint, turn };
    Kind kind = Kind::end;
    std::uint32_t slice_node = none;
    double x = 0.0, z = 0.0;
    // switch: stem, plus, minus; joint and turn: its two edges; end and cut: [0].
    std::uint32_t ports[3] = {none, none, none};
    std::uint8_t degree = 0;
    std::vector<std::uint32_t> signals; // the slice's signals standing here
    double s = 0.0;                     // metres along the station (topological)
    double number_s = 0.0;              // s by the pieces' plain order: the switches' numbers (slice.cpp)
    int component = 0;
    // The layout.
    int row = 0;
    double col = 0.0;
    int unit = -1;          // a unit's own node (on its row)
    std::string number;     // a switch's
    int stub = 0;           // a cut's stretch drawn to the left (-1) or right (+1)
    // A signal on a connector put on a row between its run's ends, which
    // leaves both its switches on a diagonal (place_free_nodes).
    bool between = false;
    bool low = false; // of a line's end drawn on a row by the switch it came from (Work::low_throats)
    std::uint32_t var = none; // its column's variable
};

struct Edge {
    std::uint32_t a = 0, b = 0;
    double length = 0.0;
    std::vector<std::array<double, 2>> line; // a to b
    std::shared_ptr<const std::vector<double>> sums; // the line's length up to each of its points (prepare; point_at_s)
    std::uint32_t slice_edge = 0;
    double from = 0.0, to = 0.0; // along the slice edge at a and b
    int track = -1;
    int orient = +1;  // +1: s grows from a to b
    std::uint32_t run = none;
    // The drawing: the row its horizontal part keeps (none: a straight
    // diagonal from its low end), the diagonals' rows at each end.
    bool has_home = false;
    int home = 0;
    // A long connector across rows: level on its low end's row up to its
    // bend (a column variable), there the diagonal, where its real track
    // crosses between the rows; none: the diagonal at an end.
    std::uint32_t bend = none;
    double bend_s = 0.0;
    int lead_lo = 0, lead_hi = 0; // a bend's least level part at the low and high end (no bend: the level part's in all)
    bool pure = false;            // one diagonal end to end (it diverges at both its switches)
    // The rows the geometry gives along it, from its low end: (s, row).
    std::vector<std::array<double, 2>> profile;
    std::string section;
    // A double slip's through piece that crosses the slip's level line on
    // its way between the rows (its X): no order kept on the row it crosses.
    bool slip_cross = false;
    // A double slip's curve (one switch's line to the other line's switch at
    // the far end): drawn along the slip's X, half on each line through its
    // centre, so that the slip reads as one X with its four switches.
    bool slip_curve = false;
};

// A double slip (английская стрелка): four switches, two through lines
// crossing at its centre (a diamond), each switch's other branch the slip
// curve to the line across. Laid out as one symbol: the level line's two
// switches on its row, the other line's a row over it at one end and a row
// under it at the other, its two pieces crossing as an X, the two ends
// each in one column. The crossing line runs a step along the level one in
// the middle, as a console on site has it: a slip, not a crossing without
// switches (a photograph from the author of the consoles' rules, 2026-12-28).
inline constexpr double slip_step = 0.4; // columns
struct Slip {
    std::uint32_t lw = 0xFFFFFFFFu, le = 0xFFFFFFFFu; // the level line's switches, low s and high s
    std::uint32_t dw = 0xFFFFFFFFu, de = 0xFFFFFFFFu; // the crossing line's
    std::uint32_t level = 0xFFFFFFFFu, cross = 0xFFFFFFFFu; // the two through pieces
    std::uint32_t curves[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};   // the two slip curves
    int side = 0;  // +1: the crossing line comes from above the level line (dw a row up)
    int unit = -1; // the level line's unit
    double s_lo = 0.0, s_hi = 0.0;
};

// A path between switches, ends and cuts through joints (signals).
struct Run {
    std::vector<std::uint32_t> edges; // in order from `first` to `last`
    std::uint32_t first = 0, last = 0; // nodes at its ends
    double length = 0.0;
    bool body = false;
    int unit = -1;
    int track = -1;
    double s_lo = 0.0, s_hi = 0.0;
};

struct Unit {
    std::vector<std::uint32_t> runs;
    double s_lo = 0.0, s_hi = 0.0;
    int row = 0;
    int track = -1; // a numbered track on it
    bool main = false;
    double length = 0.0;
};

// One column constraint: x[to] >= x[from] + gap.
struct Constraint {
    std::uint32_t from = 0, to = 0;
    double gap = 0.0;
    int kind = 0; // 0 the track, 1 a row's order, 2 a label's room, 3 an edit; the highest kind is dropped first
    double weight = 1.0;
};

struct BandItem {
    // Its extent along x: [x[var] + lo, x[var] + hi].
    std::uint32_t var = 0;
    double lo = 0.0, hi = 0.0;
    double s = 0.0;
    int band = 0; // between row `band` and `band + 1`
    std::string text;
    int owner = -1; // a signal's node, to tell its own head and name apart
    // A spaced layout (BuildOptions): by the band's lower row (-1), by its
    // upper row (+1) — the two do not meet — or all of the band (0).
    int half = 0;
};

// A ladder of switches (стрелочная улица): each sends a track off to one side, the same one all along, and
// the line goes on to the next switch by its other way. Drawn as one slanting line, each switch on the row
// of the track it sends off (testers 2026-12-28, Краснодар-1's 37, 39, 45 and 59-75: some lay level, and
// their tracks climbed from them one after another; its 47-53 «сделаны отлично»). streets.cpp.
inline constexpr std::size_t least_ladder = 2; // its switches: three tracks
struct Street {
    struct Switch {
        std::uint32_t node = 0;
        int side = 0;                    // the port of the way it sends off
        std::uint32_t run = 0xFFFFFFFFu; // the body run whose row that way lies on
    };
    int dir = 0; // the way its rows go from the first switch (entered by its stem) to the last: +1 up, -1 down
    std::vector<Switch> switches;
    std::uint32_t last = 0xFFFFFFFFu; // the run the last switch's other way leads to
};

// What this thread's drawing has taken so far (build.cpp starts it anew for each one).
[[nodiscard]] Report::Effort& effort();

// Two runs that stand side by side on the ground, 2.5-8 m apart: the lower one there first.
struct NearRuns {
    std::uint32_t below = 0, above = 0;
    double s_lo = 0.0, s_hi = 0.0;
    double metres = 0.0;
};

struct Work {
    const Slice* slice = nullptr;
    BuildOptions options;
    std::vector<Node> nodes;
    std::vector<Edge> edges;
    std::vector<Run> runs;
    std::vector<Unit> units;
    std::vector<int> signal_node; // by the slice's signal: its node, -1 none
    std::vector<int> signal_dir;  // its trains' way on the diagram, +1 right
    std::vector<bool> signal_hidden;
    // The columns' variables: the nodes' first, then the track labels'.
    std::size_t vars = 0;
    std::size_t bend_count = 0; // variables after the nodes', before the track labels'
    // The labels' room between the band items outside the parks' views: 1
    // at reference_unit px a column, 0 none (the whole station is an
    // overview whose labels hide by the zoom).
    double label_room = 0.0;
    std::vector<double> x;
    std::vector<Constraint> constraints;
    std::vector<BandItem> band_items;
    struct TrackLabel {
        int track = -1;
        std::uint32_t var = 0;
        std::uint32_t left = 0, right = 0; // the body's ends (nodes)
        int row = 0;
        std::string text;
        double width = 0.0; // columns
        bool below = false; // under its line: a platform's bar over it (labels_off_platforms)
    };
    std::vector<TrackLabel> track_labels;
    // Two tracks of one number, each on a line of its own: the number over the longest only, over those with a
    // level piece between two nodes of their row too, over all of them (labels.cpp; build.cpp, on the finished
    // drawing).
    enum class Numbers : std::uint8_t { one, level, each };
    Numbers numbers = Numbers::one;
    std::vector<std::pair<int, int>> row_edits;    // unit, amount
    std::vector<std::pair<std::uint32_t, int>> column_edits; // node, amount
    bool keep_blocks = false; // a node's block on its row kept whole (columns.cpp)
    bool blocks_moved = false; // so kept, something had to go out of one: else the columns are those found without it
    bool if_blocks_move = false; // no columns wanted where nothing had to (build.cpp)
    // Where the main lines may step a row (main_steps' joints), in the drawings held against one that is
    // there already (build.cpp); anywhere at a switch without.
    std::optional<std::set<std::pair<std::uint32_t, std::uint32_t>>> main_joints;
    bool join_slips = false; // a double slip's level line one line through it, whatever its two sides are (rows.cpp)
    // A switch a line comes to by a slant on the row of the way nearer to where it comes from (rows.cpp,
    // place_free_nodes), and with `links` the short ways between two such switches slants too, whatever line they
    // are of. build.cpp keeps the best of the three drawings.
    enum class Slants : std::uint8_t { none, switches, links };
    Slants slants = Slants::none;
    // The switches whose lines' ends are drawn by the switch they came from (LowThroat), in the drawings tried so.
    std::set<std::uint32_t> low_throats;
    // The scissors' switches drawn on the row of their track's other switch there (BentScissors), in the drawings tried so.
    std::set<std::uint32_t> on_track;
    bool free_crossings = false; // lines that cross on site have no order between them on a row they share (columns.cpp)
    // Every numbered track at the station's scale (columns.cpp; build.cpp sets it for the
    // finished drawing's last solution only).
    bool length_rule = false;
    double track_scale = 0.0; // the scale it took, columns per metre (0: none yet)
    double scale_most = 0.0;  // and no more than this (0: any): a try that moves a switch or two on a drawing keeps its scale
    // On a console's layout (build.cpp sets it for the last solution): its labels over one another
    // in its window on the drawing as the columns stand; each try of the length rule kept only where
    // this does not grow, as its faults.
    std::function<std::size_t(Work&)> label_pairs;
    // The level crossings' roads each in one column, on the finished drawing's columns (columns.cpp; build.cpp
    // sets it for one more solution). By the slice's road: the tracks it meets here, those in its column.
    bool road_rule = false;
    struct RoadDrawn {
        std::size_t tracks = 0, in_line = 0;
    };
    std::vector<RoadDrawn> roads_drawn;
    // The signals that stand abreast before a throat (abreast_signals) each group in one column, on the finished
    // drawing's columns (columns.cpp; build.cpp sets it for one more solution).
    bool abreast_rule = false;
    // The dead ends stopped before a line they do not cross on the ground (build.cpp, dead_ends_across): their
    // length on the ground is not asked for (length_rule). Runs.
    std::set<std::uint32_t> cut_short;
    // The labels' order along each row the finished drawing's columns were solved with (build.cpp).
    std::vector<double> column_order;
    // A track's labels on the side of its line with no platform's bar near it (labels.cpp,
    // label_items; build.cpp keeps it where the drawing has no more faults so): by the slice's
    // signal, drawn on the other side of its track.
    bool labels_off_platforms = false;
    // Those sides given on finished columns, which were found without them (build.cpp's last pass): found so again.
    bool sides_after = false;
    std::vector<char> signal_other_side;
    std::vector<std::string> label_edits_track;   // by slice track: its text, empty none
    std::vector<std::pair<std::string, std::string>> label_edits_exit; // beyond, text
    std::vector<std::pair<std::string, std::string>> section_names;   // the builder's name, the author's
    // Units: below, above, the rows at least between them (2 where a
    // double slip's crossing line needs a row between them).
    struct Above {
        int below = 0, above = 0, gap = 1;
    };
    std::vector<Above> dag;
    std::vector<Slip> slips;
    struct Relation {
        int below = 0, above = 0;
        double distance = 0.0; // metres across
        double strength = 0.0;
    };
    std::vector<Relation> relations;
    // A unit that came out on a cut's row past the cut and was moved off it (rows.cpp): the cut, the unit.
    std::vector<std::pair<std::uint32_t, int>> past_cut;
    // Lines that may step a row (rows.cpp, build.cpp's second way of the rows): with soft_joins
    // a line is not joined through a dead end's tail or a piece that curves away; the two units
    // as (the tail's or the curve's, the line's), the first drawn on the second's row where its
    // relations allow.
    bool soft_joins = false;
    std::vector<std::pair<int, int>> soft_links;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> soft_link_runs; // by soft_links: their runs
    // Runs joined all the same (build.cpp: the line stepped too many rows there), either order.
    std::set<std::pair<std::uint32_t, std::uint32_t>> joined_runs;
    // A platform of the slice's (by Slice::platforms; rows.cpp, platform_sides): the side of
    // its track it stands on, found on the ground (+1 left of the way s grows, drawn above the
    // track; -1 right, below; 0 not known: room on neither side, or the same on both), the
    // ground's room that way (metres to the next track), its track's unit, its stretch along s.
    struct PlatformPlace {
        int side = 0;
        double room = 0.0;
        int unit = -1;
        double s_lo = 0.0, s_hi = 0.0;
        // Its bar (rows.cpp, place_platforms; after the rows): the row of its track's line it is
        // drawn along, its bar's lower and upper edge (rows, y up), its island (-1: a side
        // platform; else the island's number: the bars of one drawn as one line).
        bool placed = false;
        int row = 0;
        double y0 = 0.0, y1 = 0.0;
        int island = -1;
    };
    std::vector<PlatformPlace> platform_places;
    // The pairs of edges (the lower first) whose lines cross on site (crossings.cpp,
    // real_crossing_edges). The plan's lines and the edges' ends stay as prepare() made them, so
    // build.cpp works them out once and every count_crossings of the station's drawings reads
    // them (null: count_crossings works them out itself).
    std::shared_ptr<const std::set<std::pair<std::uint32_t, std::uint32_t>>> real_edge_pairs;
    std::shared_ptr<const std::vector<std::pair<std::uint32_t, std::uint32_t>>> real_runs; // of them, by runs (real_crossing_runs)
    // And the runs side by side on the ground (near_rows.cpp, near_on_ground), for every near_runs of theirs.
    std::shared_ptr<const std::vector<NearRuns>> near_on_ground;
    std::vector<std::vector<std::uint32_t>> adjacent; // node -> edges
    // The ladders drawn as slanting lines (find_streets; build.cpp), and by node the port of the way that
    // leaves its switch level there, 0 none (place_free_nodes).
    std::vector<Street> streets;
    std::vector<char> street_side;
    // The edges of the main lines (main_lines.cpp): level at the switches they pass, a bend only
    // between them (choose_drawing). Empty: none.
    std::vector<char> main_edges;
    std::vector<bool> placed;                       // a node's row is known
    Report* report = nullptr;
    int min_row = 0, max_row = 0;

    [[nodiscard]] std::uint32_t other(const Edge& e, const std::uint32_t n) const { return e.a == n ? e.b : e.a; }
    // s at the low and high end of an edge.
    [[nodiscard]] std::uint32_t low(const Edge& e) const { return nodes[e.a].s <= nodes[e.b].s ? e.a : e.b; }
    [[nodiscard]] std::uint32_t high(const Edge& e) const { return nodes[e.a].s <= nodes[e.b].s ? e.b : e.a; }
    // A trap switch's dead end, drawn as a short stub (Slice::Node::trap); none where v is no such switch.
    [[nodiscard]] std::uint32_t trap_stub(const std::uint32_t v) const {
        const auto trap = nodes[v].slice_node != none ? slice->nodes[nodes[v].slice_node].trap : std::uint8_t{0};
        const auto e = trap == 0 ? none : nodes[v].ports[trap];
        return e != none && edges[e].a != edges[e].b && nodes[other(edges[e], v)].kind == Node::Kind::end ? e : none;
    }
};

// A line that turns back amid a track (Node::Kind::turn), drawn round from the one of its rows to the other: a
// dispatcher among the testers, 2026-12-31, on Ильичёвск-I's 2Б, drawn as a corner and nine columns of empty track:
// «Петлю надо скруглить и покороче сделать». The node is at the arc's outermost point, halfway between the rows,
// whichever of them Node::row names. A console's layout only: the overview (openrts-signalling's, shown nowhere else)
// keeps the corner. crossings.cpp.
inline constexpr double turn_radius = 2.0; // rows: a loop over more of them goes upright between its two bends
struct TurnArc {
    int below = 0, above = 0; // the rows it joins
    double radius = 0.0;      // rows
    double reach = 0.0;       // columns from its outermost point to where its lines go on level
    double room = 0.0;        // the same in whole columns, with a little of the level line
    int side = +1;            // the way its lines go from it: +1 right, -1 left
    // Columns from its outermost point where it passes a height between its rows.
    [[nodiscard]] double off(double y) const;
};
[[nodiscard]] std::optional<TurnArc> turn_arc(const Work& w, std::uint32_t node);
// A line with such a turn at one of its ends: as long as what stands on it asks, not as it is on the ground.
[[nodiscard]] inline bool loop(const Work& w, const Run& R) {
    return w.options.spaced() && (w.nodes[R.first].kind == Node::Kind::turn || w.nodes[R.last].kind == Node::Kind::turn);
}

// slice.cpp
void prepare(Work& w);
// The world's point on an edge at s (between its ends' s).
[[nodiscard]] std::array<double, 2> point_at_s(const Work& w, const Edge& e, double s);
[[nodiscard]] std::array<double, 2> tangent_at_s(const Work& w, const Edge& e, double s);

// rows.cpp
// The row the geometry gives a point at s, between the units beside it
// (fractional); NaN where no unit runs near.
[[nodiscard]] double geo_row(const Work& w, const std::array<double, 2>& p, double s);
// Where an edge's real track passes `row` (fractional), searched from its
// low end or its high end; nullopt if it never does.
[[nodiscard]] std::optional<double> profile_s(const Edge& e, double row, bool from_low);
void find_runs(Work& w);
// The double slips: four switches whose through pieces cross (found by the
// geometry, told from a scissors crossover by which pieces go straight on).
void find_slips(Work& w);
// Which of a slip's two through pieces is its level line: `level`, and `crossing` across it. find_slips
// takes the one along the station's way there; build() turns a slip where the station lies better so.
// The ways to two slips' crossing lines cross on site (Околицы's 126-118 and 128-120, to the slips of
// the tracks 43-64 and 42-63): their level lines three rows apart, a row for each slip's half and one
// for that crossing.
[[nodiscard]] bool slip_ways_cross(const Work& w, const Slip& a, const Slip& b);
void set_slip_lines(Work& w, Slip& sp, std::uint32_t level, std::uint32_t crossing);
void assign_rows(Work& w);
// The rows' empty rows between neighbours: over the relations, (the empty rows between the
// two)² / (1 + metres across / 6)², as the rows' descent weighs them.
// rows_from: the rows taken from that work's units instead, unit by unit through their runs
// (the same slice's other way of the rows, measured on these relations).
[[nodiscard]] double row_energy(const Work& w, const Work* rows_from = nullptr);
// Each platform's side of its track and its unit (Work::platform_places): after the units.
void platform_sides(Work& w);
// Each platform's bar (Work::PlatformPlace's placed .. island): after the rows and their edits.
void place_platforms(Work& w);
// A platform's gap, its line and the next line on its side, at most two rows where a block of
// units moved a row closes it (after the rows; dispatchers 2026-12-24): the gaps over two rows
// on the rows found, the blocks moved, the gaps left over two rows; the rows with the gaps
// closed where a block moved (nullopt: none moved).
struct PlatformGapMoves {
    std::size_t wide = 0, moves = 0, left = 0;
};
// The platforms' gaps two rows at most; with island_most 1 an island's (two platforms facing
// each other from both lines) one row at most (rows.cpp).
[[nodiscard]] std::optional<Work> close_platform_gaps(const Work& w, PlatformGapMoves& moves, int island_most = 2);
// The islands' platforms on the rows as they stand whose gap is over one row (rows.cpp).
[[nodiscard]] std::size_t wide_islands(const Work& w);
// Each platform on the rows as they stand (place_platforms, close_platform_gaps): its
// track's line (its unit's row), its side (platform_sides; a side not known: two such on
// lines a row apart and overlapping along the station face each other, any other faces
// the side with no line a row off along it, else the outer side), the rows to the next
// line that way (0: none; the nearest units overlapping its stretch along s by 10 m or a
// third of it) and those units.
struct PlatformFacing {
    bool valid = false;
    int row = 0, side = 0;
    int rows = 0;
    std::vector<int> faces;
};
[[nodiscard]] std::vector<PlatformFacing> platform_facing(const Work& w);
[[nodiscard]] bool island_at(const Work& w, const std::vector<PlatformFacing>& f, std::size_t i);
// A unit's numbered track: its longest, a main one first.
void name_unit(const Work& w, Unit& u);
void apply_row_edits(Work& w);
void place_free_nodes(Work& w);
// A line that comes from a switch and has its throat's own switch and signals a short way past it on the ground, while
// its row is many rows away: drawn at the end of that long slant they stand far from the switch they belong to
// (Ильичёвск-I's 13СС and Ч1Б, 149 and 163 m from switch 9, ten rows over it; a dispatcher among the testers,
// 2026-12-31: «13СС и Ч1Б перенеси ближе к стрелке 9»). They have room on a lower row, the first past what lies
// between: the line goes up to its own only past them. On the rows as place_free_nodes leaves them.
struct LowThroat {
    std::uint32_t from = 0, throat = 0;      // the switch the line comes from, its throat's own
    std::uint32_t way = 0, stub = 0;         // runs: between the two, the dead end at the second one
    std::vector<std::uint32_t> signals;      // the line's nodes past it that come down too
    int row = 0;                             // where to
};
[[nodiscard]] std::vector<LowThroat> low_throats(const Work& w);
// A scissors crossover: four switches of two tracks, the two crossovers between them crossing on site; three of the
// four at least go straight on along the tracks.
struct Scissors {
    std::array<std::uint32_t, 4> at{};     // the switches: 0 and 1 of the one track, 2 and 3 of the other
    std::array<std::uint32_t, 2> along{};  // the tracks' pieces between them, runs: 0-1, 2-3
    std::array<std::uint32_t, 2> across{}; // the crossovers', which cross on site: 0-2, 1-3
};
[[nodiscard]] std::vector<Scissors> scissors(const Work& w);
// One whose track is bent: a switch of it on another row than its track's other one, as its plus goes over the crossing
// and its row is that of the line there (Успенская's 186 among 186, 188, 190 and 192; a dispatcher among the testers,
// 2026-12-31: «это 4 стрелки и глухое между ними»). Drawn on that row, its line goes to its own past it.
struct BentScissors {
    std::uint32_t node = 0, to = 0;       // the switch, and its track's other one
    std::array<std::uint32_t, 3> runs{};  // between the four at `node`, no line's: the track's piece, the two crossovers
};
[[nodiscard]] std::vector<BentScissors> bent_scissors(const Work& w);
// With `level_branches`, a switch's branch that keeps its row leaves it
// level and the other on a diagonal; without, as the rows fall.
void choose_drawing(Work& w, bool level_branches);

// The faults of a drawing by where they are: the pairs of runs (the lower first) that cross though
// not on site, or touch or lie over one another; the switches whose ways leave them the same way.
struct DrawnFaults {
    std::set<std::pair<std::uint32_t, std::uint32_t>> lines;
    std::set<std::uint32_t> switches;
};

// columns.cpp
// The columns drawn past a cut (Node::stub not 0), and whether it is an access track's end on a console with
// nothing of the station farther out on its row, as the rows are now: that ends right there and its name stands
// past it. One amid the station (a depot's) is drawn as a stretch's: its name over it.
[[nodiscard]] bool ends_access(const Work& w, std::uint32_t node);
[[nodiscard]] double past_the_cut(const Work& w, std::uint32_t node);
// The other track to the same works' hand switch (Slice::Node::left_out), on the row right under this end's: one name
// between the two.
[[nodiscard]] bool names_two(const Work& w, std::uint32_t node);
// The signals of one kind that face the station side by side on its lines in, before the first switch: the
// entries, the shunting ones (Немцово's М1, М3, М5 and М7). Each group's nodes by their rows, one a line.
[[nodiscard]] std::vector<std::vector<std::uint32_t>> abreast_signals(const Work& w);
// Those of the groups drawn in one column.
[[nodiscard]] std::size_t abreast_in_column(const Work& w, const std::vector<std::vector<std::uint32_t>>& groups);

// near_rows.cpp
// The empty rows between near neighbours (2.5-8 m apart on the ground, no platform between)
// closed: the rows with the least of them, no platform's gap wider, no line out of its order,
// the station no taller; a line may step a row at a switch where that closes more than step_cost
// metres of them (a main track twice that). `held`: the faults the drawings on rows found so had
// and the drawing before did not (build.cpp), each with the times met; the lines at each keep the
// rows between them they have now, and at one met again every line that passes there. The moves
// and the steps in `moves`; nullopt: nothing moved.
struct NearGapMoves {
    std::size_t moves = 0, steps = 0;
};
inline constexpr long long step_cost = 300;     // metre-rows
inline constexpr long long platform_cost = 500; // a platform's gap a row over what it may be, with its length
struct HeldFaults {
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> lines;
    std::map<std::uint32_t, int> switches;
};
[[nodiscard]] std::vector<NearRuns> near_runs(const Work& w);
// The same by the ground alone, whatever units the runs are of or none (Work::near_on_ground).
[[nodiscard]] std::vector<NearRuns> near_on_ground(const Work& w);
// The ways between the lines no higher than they must be (a dispatcher among the testers, 2026-12-27, on
// Околицы's 67-73: «зачем такое корыто»): the rows as close_near_gaps finds them, and each row over one that
// a way climbs between the lines at its ends costs too. A line held up, or down, by nothing comes to
// its neighbours. nullopt: no line moves.
[[nodiscard]] std::optional<Work> close_climbs(const Work& from, const std::vector<NearRuns>& near, NearGapMoves& moves, const HeldFaults& held,
                                               const std::vector<std::vector<std::uint32_t>>& mains);
// A line that runs straight on over a switch on the ground and leaves its row for it on the drawing, a way beside it
// going back at that switch (Report::back_switches; a dispatcher among the testers, 2026-12-31, on Ильичёвск-I's 39-29-21
// to track 16: «если в мире она прямая, то лучше сделать прямой»).
struct StraightWay {
    std::uint32_t node = 0;          // the switch
    std::vector<std::uint32_t> runs; // the line's with a row of their own, straight on from one to the next
    std::size_t by = 0;              // of `runs`: the last before the switch, the first past it is the next one
    std::vector<std::uint32_t> beside; // the short ways with a row that part from the line's ends there: slants, where in the way
};
// Of the switches `back` with a way going back; no main line's.
[[nodiscard]] std::vector<StraightWay> straight_ways(const Work& w, const std::vector<std::uint32_t>& back);
// The rows as close_climbs and the ladders of from.streets find them, all the runs of each of these on one row, or the
// two at its switch (`whole`); the ways beside it slants with `slants`. nullopt: one has no room for it.
[[nodiscard]] std::optional<Work> level_ways(const Work& from, const std::vector<NearRuns>& near, NearGapMoves& moves,
                                             const std::vector<std::vector<std::uint32_t>>& mains, const std::vector<StraightWay>& ways, bool whole, bool slants);
// The rows the ways climb on a drawing, the first of each not counted (Report::Climbs).
[[nodiscard]] std::size_t climbs(const Work& w);
// The rows a line goes up over what it leads to on both its sides, or down under it, and comes back by the
// straight ways («корыто»: Околицы's 38-34 four rows over 22 and М5's track): of stretches shorter than `metres`.
[[nodiscard]] std::size_t humps(const Work& w, double metres);
// What the rows cost by the terms of near_rows.cpp's sums, in metre-rows: the empty ones between near
// neighbours, the ones the ways climb, the ones the main lines step; and the humps.
[[nodiscard]] long long rows_cost(const Work& w, const std::vector<std::vector<std::uint32_t>>& mains);
// Why each gap left is there (SpacingGap::why, `by`): what the rows found from `from` with `held`
// would pay with that pair closed; `kept`: the drawing on them is the one the gaps are of.
void near_gap_reasons(const Work& from, const std::vector<NearRuns>& near, const HeldFaults& held, bool kept, std::vector<SpacingGap>& gaps);
// `mains`: the station's main lines (main_lines), which step no more than they do.
[[nodiscard]] std::optional<Work> close_near_gaps(const Work& from, const std::vector<NearRuns>& near, NearGapMoves& moves, const HeldFaults& held,
                                                  const std::vector<std::vector<std::uint32_t>>& mains);
// The rows with the main lines level wherever what is above what allows it, the rest moved round them
// as little as it may be; the station may grow taller. `only`: that line alone, the others as they are
// (none: all of them); `joint`: that place of it alone, before its run of that number (none: all of
// it). nullopt: they step nowhere, or nothing helps.
[[nodiscard]] std::optional<Work> straighten_mains(const Work& from, const std::vector<NearRuns>& near, NearGapMoves& moves, const HeldFaults& held,
                                                   const std::vector<std::vector<std::uint32_t>>& mains, std::uint32_t only,
                                                   std::uint32_t joint);

// main_lines.cpp
// The station's lines from a way out on one side to one on the other, each by its runs in order: the
// way with the fewest switches by the minus (one at most), then the shortest, a main track's metres
// counting less; no two over one run. A way out with no other side (a terminus): straight on to the end of the rails,
// where that is a main track.
[[nodiscard]] std::vector<std::vector<std::uint32_t>> main_lines(const Work& w);
// The port a main line leaves a switch's stem by (1 plus, 2 minus); 0: none passes it, or it is a
// double slip's (its lines are drawn along its X).
[[nodiscard]] int main_port(const Work& w, std::uint32_t v);
// The places on the drawing where a main line turns at a switch it passes; `at`: their switches' numbers.
[[nodiscard]] std::size_t main_turns(const Work& w, std::vector<std::string>* at = nullptr);
// The rows the lines step between their level runs, all of them; `joints`: before which runs (line, number).
[[nodiscard]] std::size_t main_steps(const Work& w, const std::vector<std::vector<std::uint32_t>>& lines,
                                     std::vector<std::pair<std::uint32_t, std::uint32_t>>* joints = nullptr);

// streets.cpp
// The station's ladders by the rows as they stand: three switches or more, the tracks they send off and
// what is past the last one on rows one after another; no main line along one, no double slip in it.
// The ones of `least` switches or more, a switch in one only, the longest first; `least` 1: the switches by
// themselves too, entered from a line on the far side of both their ways.
[[nodiscard]] std::vector<Street> find_streets(const Work& w, std::size_t least = 1);
// The row a ladder's switch takes: of the way it sends off.
[[nodiscard]] int street_row(const Work& w, const Street::Switch& s);
// Its rows go one way all along, past the last switch too.
[[nodiscard]] bool street_in_order(const Work& w, const Street& street);
// near_rows.cpp
// The rows as close_climbs finds them, with these ladders' switches on the rows of the ways they send off
// and what leads to a ladder not past its first row; a ladder with no room for that is left out
// (Work::streets has the ones kept). nullopt: none is left.
[[nodiscard]] std::optional<Work> straighten_streets(const Work& from, const std::vector<NearRuns>& near, NearGapMoves& moves, const HeldFaults& held,
                                                     const std::vector<std::vector<std::uint32_t>>& mains, std::vector<Street> streets);

// crossings.cpp
struct Polyline {
    std::uint32_t edge = 0;
    std::vector<Point> points;
};
// With `slip_steps` a double slip's slanting line has its step (slip_step): the finished drawing's. The
// faults are counted without it (a third line over a slip crosses the slanting one there, not lies on it).
[[nodiscard]] std::vector<Polyline> drawn_edges(const Work& w, bool slip_steps = false);
// The pairs of edges (the lower first) whose lines cross on site: the plan's lines, the same for
// every drawing of the station (Work::real_edge_pairs).
[[nodiscard]] std::set<std::pair<std::uint32_t, std::uint32_t>> real_crossing_edges(const Work& w);
[[nodiscard]] std::vector<std::pair<std::uint32_t, std::uint32_t>> real_crossing_runs(const Work& w, const std::set<std::pair<std::uint32_t, std::uint32_t>>& edges); // their runs
void count_crossings(const Work& w, Report& report, DrawnFaults* faults = nullptr);
// The extra crossings, the bad switches and the overlaps it counts, no more: every solution of the columns is asked for them.
[[nodiscard]] std::tuple<std::size_t, std::size_t, std::size_t> count_faults(const Work& w);
// The dead ends drawn on through slants of lines they do not cross on site: each with those slants, the
// nearest to its switch first.
struct DeadEndAcross {
    std::uint32_t run = 0, stop = 0; // its end's node
    std::uint32_t before = 0;        // the node next to it: its last signal or its switch
    bool right = false;              // the end is the way the columns grow
    struct Slant {
        std::uint32_t var = 0; // `off` columns past this one
        double off = 0.0, x = 0.0;
        double s = 0.0; // along the station, as the rows' order has it (columns.cpp)
    };
    std::vector<Slant> slants;
};
[[nodiscard]] std::vector<DeadEndAcross> dead_ends_across(const Work& w);

// columns.cpp
// With `order`, the columns of an earlier try with no labels: each band's
// labels keep the order their owners had there.
void assign_columns(Work& w, const std::vector<double>* order = nullptr);

// labels.cpp
[[nodiscard]] double text_width_em(std::string_view text, bool bold);
[[nodiscard]] bool has_descender(std::string_view text);
void label_items(Work& w);
[[nodiscard]] double signal_head_px(std::size_t lenses, double unit);
// A label's name in overlapping_labels: a signal's by its name and place, a track's number by its
// section, text and row (a park's view slides it along its line).
[[nodiscard]] std::string signal_label_id(const SignalGlyph& s);
[[nodiscard]] std::string switch_label_id(const SwitchGlyph& s);
[[nodiscard]] std::string track_label_id(const Label& l);
// The pairs of overlapping texts count_labels counts, by their labels' names (a switch's number by
// its number and place, a section's "c", a neighbour's name "e" and its text).
[[nodiscard]] std::vector<std::pair<std::string, std::string>> overlapping_labels(const Layout& layout, const LabelView& view);
// The labels over a signal's lamps in a view (count_labels' over_lamps), by the same names.
[[nodiscard]] std::vector<std::string> labels_over_lamps(const Layout& layout, const LabelView& view);
struct LabelBox {
    double x0, y0, x1, y1;
    [[nodiscard]] bool overlaps(const LabelBox& o, const double tol = 0.5) const {
        return std::min(x1, o.x1) - std::max(x0, o.x0) > tol && std::min(y1, o.y1) - std::max(y0, o.y0) > tol;
    }
};
// A layout's labels in a view, counted as count_labels counts them and again as one after another is tried elsewhere:
// what no such try changes (the texts' widths, the switches' ways, the tracks' lines by their height) is found once.
// The counts of a station's labels took most of its drawings' time (2026-12-31, Успенская: 180 000 of them). The layout
// stays where it is, its lines, its window and the number of its things as they were.
class LabelBoard {
public:
    LabelBoard(const Layout& layout, const LabelView& view);
    struct Count {
        std::size_t overlaps = 0, over_lamps = 0, on_tracks = 0, over_tracks = 0, past_branch = 0; // LabelCount's
    };
    // The labels as they stand on the layout now; without `tracks` those over a track's line are not counted.
    [[nodiscard]] Count count(bool tracks = true);
    // LabelCount whole, its boxes and its first pairs too.
    [[nodiscard]] LabelCount whole();
    // Of the labels last counted: the pairs over one another and those over lamps, by their names (overlapping_labels);
    // the first pairs' texts as LabelCount::pairs has them.
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> pairs() const;
    [[nodiscard]] std::vector<std::string> over_lamps() const;
    [[nodiscard]] std::vector<std::string> pair_texts() const;
    // Another neighbour's name there: over none of the labels last counted, with `tracks` over no track's line either.
    [[nodiscard]] bool room_for(const StretchEnd& end, bool tracks);
    // The pairs in all, the labels last counted as they are but this one of the tracks' numbers at each of these columns.
    [[nodiscard]] std::vector<std::size_t> overlaps_along(std::size_t track_label, const std::vector<double>& columns) const;
    // px per column (LabelCount::unit).
    [[nodiscard]] double unit() const { return ux_; }

private:
    using Box = LabelBox;
    struct Size {
        double em = 0.0;
        bool descends = false;
    };
    struct Text {
        Box box;
        std::uint8_t kind; // Kind
        std::uint32_t index;
    };
    struct SwitchPlace {
        std::array<double, 2> at{}, minus{};
        double lp = 0.0, ux = 0.0, uy = 0.0, nx = 0.0, ny = 0.0;
        double wpx = 0.0, reach = 0.0;
        Size size;
    };
    struct Line {
        std::array<double, 2> p, q;
    };
    // Boxes or lines by the rows they stand on, for what may touch one.
    struct Shelves {
        double low = 0.0, height = 1.0;
        std::size_t rows = 1;
        [[nodiscard]] std::size_t row(double y) const;
    };
    enum Kind : std::uint8_t { switch_number, signal_name, track_number, section_name, end_name };

    [[nodiscard]] std::array<double, 2> grid(const Point p) const { return {ox_ + p.x * ux_, oy_ - p.y * uy_}; }
    [[nodiscard]] bool inside(const Box& b) const;
    [[nodiscard]] bool over_a_line(const Box& core);
    [[nodiscard]] Box track_box(const Label& l, const Size& size, double x) const;
    [[nodiscard]] Box end_box(const StretchEnd& e, const Size& size) const;
    void read(bool switches, bool tracks);
    void find_pairs();
    [[nodiscard]] std::string text_of(const Text& t) const;
    [[nodiscard]] std::string name_of(const Text& t) const;

    const Layout* layout_;
    LabelView view_;
    double u_ = 0.0, ux_ = 0.0, uy_ = 0.0, ox_ = 0.0, oy_ = 0.0, lw_ = 0.0;
    double f_track_ = 0.0, f_small_ = 0.0, f_sig_ = 0.0, f_sw_ = 0.0, f_sec_ = 0.0, f_st_ = 0.0;
    std::vector<SwitchPlace> switches_;
    std::vector<Size> signals_, track_labels_, section_labels_, stretch_ends_;
    std::vector<std::size_t> lenses_;
    // The lines, by shelf one after another: lines_[first_line_[r]] .. lines_[first_line_[r + 1]].
    bool lines_ready_ = false;
    Shelves line_shelves_;
    std::vector<std::uint32_t> first_line_;
    std::vector<Line> lines_;
    std::vector<std::vector<Box>> placed_; // the switches' numbers slid so far, by shelf
    std::vector<Text> texts_;
    std::vector<Box> lamps_, masts_;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pairs_; // of texts_, in their order
    std::vector<std::uint32_t> on_lamps_;
    std::vector<std::uint32_t> by_height_;
    Count count_;
};

// edits.cpp
void read_edits(Work& w, std::span<const Edit> edits, Report& report);

} // namespace openrts::diagram::detail
