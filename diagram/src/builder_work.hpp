#pragma once

// The builder's working state (builder.hpp), shared by its passes:
// slice.cpp (the graph, its orientation and s), rows.cpp, crossings.cpp,
// columns.cpp, labels.cpp, edits.cpp and build.cpp.

#include <openrts/diagram/builder.hpp>

#include <array>
#include <cstdint>
#include <limits>
#include <string>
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
    int component = 0;
    // The layout.
    int row = 0;
    double col = 0.0;
    int unit = -1;          // a unit's own node (on its row)
    std::string number;     // a switch's
    int stub = 0;           // a cut's stretch drawn to the left (-1) or right (+1)
    std::uint32_t var = none; // its column's variable
};

struct Edge {
    std::uint32_t a = 0, b = 0;
    double length = 0.0;
    std::vector<std::array<double, 2>> line; // a to b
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
    };
    std::vector<TrackLabel> track_labels;
    std::vector<std::pair<int, int>> row_edits;    // unit, amount
    std::vector<std::pair<std::uint32_t, int>> column_edits; // node, amount
    std::vector<std::string> label_edits_track;   // by slice track: its text, empty none
    std::vector<std::pair<std::string, std::string>> label_edits_exit; // beyond, text
    std::vector<std::pair<std::string, std::string>> section_names;   // the builder's name, the author's
    std::vector<std::pair<int, int>> dag;          // units: below, above
    struct Relation {
        int below = 0, above = 0;
        double distance = 0.0; // metres across
        double strength = 0.0;
    };
    std::vector<Relation> relations;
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
void assign_rows(Work& w);
void apply_row_edits(Work& w);
void place_free_nodes(Work& w);
// With `level_branches`, a switch's branch that keeps its row leaves it
// level and the other on a diagonal; without, as the rows fall.
void choose_drawing(Work& w, bool level_branches);

// crossings.cpp
struct Polyline {
    std::uint32_t edge = 0;
    std::vector<Point> points;
};
[[nodiscard]] std::vector<Polyline> drawn_edges(const Work& w);
void count_crossings(const Work& w, Report& report);

// columns.cpp
// With `order`, the columns of an earlier try with no labels: each band's
// labels keep the order their owners had there.
void assign_columns(Work& w, const std::vector<double>* order = nullptr);

// labels.cpp
[[nodiscard]] double text_width_em(std::string_view text, bool bold);
[[nodiscard]] bool has_descender(std::string_view text);
void label_items(Work& w);
[[nodiscard]] double signal_head_px(std::size_t lenses, double unit);

// edits.cpp
void read_edits(Work& w, std::span<const Edit> edits, Report& report);

} // namespace openrts::diagram::detail
