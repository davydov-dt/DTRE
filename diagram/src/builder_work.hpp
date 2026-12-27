#pragma once

// The builder's working state (builder.hpp), shared by its passes:
// slice.cpp (the graph, its orientation and s), rows.cpp, crossings.cpp,
// columns.cpp, labels.cpp, edits.cpp and build.cpp.

#include <openrts/diagram/builder.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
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

struct Node {
    enum class Kind : std::uint8_t { switch_, end, cut, joint };
    Kind kind = Kind::end;
    std::uint32_t slice_node = none;
    double x = 0.0, z = 0.0;
    // switch: stem, plus, minus; joint: its two edges; end and cut: [0].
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
    int lead_lo = 0, lead_hi = 0; // a bend's least level part at the low and high end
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
// each in one column.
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
    std::vector<std::pair<int, int>> row_edits;    // unit, amount
    std::vector<std::pair<std::uint32_t, int>> column_edits; // node, amount
    bool keep_blocks = false; // a node's block on its row kept whole (columns.cpp)
    // Every numbered track at the station's scale (columns.cpp; build.cpp sets it for the
    // finished drawing's last solution only).
    bool length_rule = false;
    // On a console's layout (build.cpp sets it for the last solution): its labels over one another
    // in its window on the drawing as the columns stand; each try of the length rule kept only where
    // this does not grow, as its faults.
    std::function<std::size_t(Work&)> label_pairs;
    // The labels' order along each row the finished drawing's columns were solved with (build.cpp).
    std::vector<double> column_order;
    // A track's labels on the side of its line with no platform's bar near it (labels.cpp,
    // label_items; build.cpp keeps it where the drawing has no more faults so): by the slice's
    // signal, drawn on the other side of its track.
    bool labels_off_platforms = false;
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
    std::vector<std::vector<std::uint32_t>> adjacent; // node -> edges
    std::vector<bool> placed;                       // a node's row is known
    Report* report = nullptr;
    int min_row = 0, max_row = 0;

    [[nodiscard]] std::uint32_t other(const Edge& e, const std::uint32_t n) const { return e.a == n ? e.b : e.a; }
    // s at the low and high end of an edge.
    [[nodiscard]] std::uint32_t low(const Edge& e) const { return nodes[e.a].s <= nodes[e.b].s ? e.a : e.b; }
    [[nodiscard]] std::uint32_t high(const Edge& e) const { return nodes[e.a].s <= nodes[e.b].s ? e.b : e.a; }
};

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
// With `level_branches`, a switch's branch that keeps its row leaves it
// level and the other on a diagonal; without, as the rows fall.
void choose_drawing(Work& w, bool level_branches);

// The faults of a drawing by where they are: the pairs of runs (the lower first) that cross though
// not on site, or touch or lie over one another; the switches whose ways leave them the same way.
struct DrawnFaults {
    std::set<std::pair<std::uint32_t, std::uint32_t>> lines;
    std::set<std::uint32_t> switches;
};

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
// Two runs that stand side by side on the ground, 2.5-8 m apart: the lower one there first.
struct NearRuns {
    std::uint32_t below = 0, above = 0;
    double s_lo = 0.0, s_hi = 0.0;
    double metres = 0.0;
};
[[nodiscard]] std::vector<NearRuns> near_runs(const Work& w);
// Why each gap left is there (SpacingGap::why, `by`): what the rows found from `from` with `held`
// would pay with that pair closed; `kept`: the drawing on them is the one the gaps are of.
void near_gap_reasons(const Work& from, const std::vector<NearRuns>& near, const HeldFaults& held, bool kept, std::vector<SpacingGap>& gaps);
[[nodiscard]] std::optional<Work> close_near_gaps(const Work& from, const std::vector<NearRuns>& near, NearGapMoves& moves, const HeldFaults& held);

// crossings.cpp
struct Polyline {
    std::uint32_t edge = 0;
    std::vector<Point> points;
};
[[nodiscard]] std::vector<Polyline> drawn_edges(const Work& w);
// The pairs of edges (the lower first) whose lines cross on site: the plan's lines, the same for
// every drawing of the station (Work::real_edge_pairs).
[[nodiscard]] std::set<std::pair<std::uint32_t, std::uint32_t>> real_crossing_edges(const Work& w);
void count_crossings(const Work& w, Report& report, DrawnFaults* faults = nullptr);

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

// edits.cpp
void read_edits(Work& w, std::span<const Edit> edits, Report& report);

} // namespace openrts::diagram::detail
