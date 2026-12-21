#pragma once

// The station diagram's builder (docs/native-signalling-implementation.md,
// "The diagram", stage 1a): a station cut out of the route's track at its
// entry signals (Slice), laid out on a grid (build) into the Layout the
// consoles draw (layout.hpp, draw.hpp). No ImGui, no simulation: the slice
// is plain data, made from the derivation's RouteTrack and Station
// (signalling/derive_stations.hpp) or written by a test.
//
// The builder (research G, its prototype on Краснодар-1): the along
// coordinate s by topology (each piece oriented by its switches, s by least
// squares over the pieces' lengths, each a spring as stiff as it is short,
// never the world's x); rows for the tracks from a DAG of «above/below»
// found by the local geometry and by the way a switch's branches part, the
// longest path, the main tracks I/II pulled to the middle, a slip's
// switches on two rows a side; each switch's branch that keeps its row
// leaves it level, a long connector across rows turns where its real track
// passes between them; columns by difference constraints (longest paths,
// SPFA; a contradiction drops the weakest) with the labels' room where a
// park's view shows them (the whole station is an overview whose labels
// hide by the zoom), then pulled tight; of the two ways to draw the
// branches the one with fewer extra crossings kept; the labels counted as
// the consoles draw them. Ties are broken by (s, id): the same slice gives
// the same layout on every machine.
//
// Edits are constraints, not coordinates: «track 7 one row up» and «switch
// 23 two columns along» stay true when the station is built again; an edit
// whose object is gone is reported, never applied elsewhere.

#include <openrts/diagram/layout.hpp>
#include <openrts/signalling/derive_stations.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::diagram {

inline constexpr std::uint32_t no_edge = 0xFFFFFFFFu;

// A station cut out of the track: its switches, ends and cuts, the pieces
// between them (metres), its signals, tracks and parks.
struct Slice {
    struct Node {
        enum class Kind : std::uint8_t { switch_, end, cut };
        Kind kind = Kind::end;
        double x = 0.0, z = 0.0; // metres (east, north)
        // A switch: its stem, plus (normal) and minus edges; an end or a cut: [0].
        std::uint32_t edges[3] = {no_edge, no_edge, no_edge};
        // A switch's junction (TDB node) and world object: its key with its number.
        std::uint32_t tdb = 0;
        std::int32_t tile_x = 0, tile_z = 0;
        std::uint32_t uid = 0;
        // A cut: the entry signal standing there (signals, -1 none), the station past it.
        int signal = -1;
        std::string beyond;
    };
    struct Edge {
        std::uint32_t a = 0, b = 0;
        double length = 0.0;
        std::vector<std::array<double, 2>> line; // a to b, metres
        std::uint32_t tdb = 0;                   // its TDB vector node
        double from = 0.0, to = 0.0;             // along it, at a and at b
        int track = -1;                          // the station's track it is part of
        struct Part {
            int track = -1;
            double from = 0.0, to = 0.0; // along the TDB node, from < to
        };
        std::vector<Part> parts; // every station track on it
    };
    struct Signal {
        std::uint32_t edge = 0;
        double at = 0.0; // metres from the edge's a
        int dir = +1;    // +1: its trains run a → b
        std::string name;
        SignalKind kind = SignalKind::exit;
        std::string lenses;
        bool wrong_track = false;
        std::vector<std::uint32_t> items; // TDB signal items
    };
    struct Track {
        std::string number;
        std::string park;
        std::string purpose;
        bool main = false;
        bool platform = false;
    };
    std::string station;
    std::vector<Node> nodes;
    std::vector<Edge> edges;
    std::vector<Signal> signals;
    std::vector<Track> tracks;
    std::vector<std::string> parks;
};

// A station of the route's derivation cut out at its entry signals.
[[nodiscard]] Slice slice(const signalling::RouteTrack& track, const signalling::DerivedStation& station);

enum class EditKind : std::uint8_t {
    row,    // a track up (+) or down (−) by rows
    column, // a switch along: right (+) or left (−) by columns
    hide,   // a signal not drawn
    label,  // a track's or a neighbour's text, a section's name
};

// An edit of the author's (signalling.json5) or the dispatcher's (his own
// layout): what it names by key («track:7», «switch:23», «signal:НМ9»,
// «exit:Краснодар-2», «section:37СП»), and a switch's junction place
// (tile_x,tile_z,uid) to find it after its number changed. A section's
// label renames the builder's section (several to one name: one section,
// «37-43СП»); the routes take the names the diagram has.
struct Edit {
    std::string object;
    EditKind kind = EditKind::row;
    int amount = 0;
    std::string text;
    std::string place;
};

struct LabelCount {
    std::size_t labels = 0;      // drawn texts counted
    std::size_t overlaps = 0;    // pairs of texts that overlap
    std::size_t over_lamps = 0;  // texts over a signal's lamps
    std::size_t over_tracks = 0; // neighbours' names across a track's line
    double unit = 0.0;           // px per column
    double glyph = 0.0;          // px of the drawing's unit (the column's over the view's xscale)
    double track_px = 0.0;       // the track numbers' font (ImGui px, ascent to descent)
    double signal_px = 0.0;      // the signals' names'
    double switch_px = 0.0;      // the switches' numbers'
    std::vector<std::string> pairs; // the overlapping texts, "a / b" (the first few)
};

struct Report {
    std::vector<std::string> lines; // remarks, in the interface's language
    std::size_t switches = 0, switches_placed = 0;
    std::size_t tracks = 0, tracks_placed = 0;
    std::size_t signals = 0, signals_placed = 0;
    std::size_t real_crossings = 0;  // pieces crossing on site (diamonds, overpasses)
    std::size_t kept_crossings = 0;  // of them on the diagram
    std::size_t extra_crossings = 0; // on the diagram, not on site
    std::size_t overlaps = 0;        // pieces drawn over one another
    std::size_t bad_switches = 0;    // a switch whose two ways leave the same way
    std::vector<std::string> bad_switch_numbers; // their numbers
    std::size_t orientation_conflicts = 0;
    std::size_t dropped_relations = 0;
    std::size_t dropped_constraints = 0;
    std::size_t edits_applied = 0, edits_lost = 0;
    int columns = 0, rows = 0;
    double s_residual_max = 0.0; // metres
    double milliseconds = 0.0;
    LabelCount whole; // the whole station at 1920 × 1080
};

// What each drawn thing stands for: the keys stage 1 joins its sections,
// switches and signals by (TDB nodes and items).
struct LayoutSource {
    struct Piece {
        std::uint32_t edge = no_edge; // the slice's
        std::uint32_t tdb = 0;        // its TDB vector node
        double from = 0.0, to = 0.0;  // along it
        int track = -1;               // the slice's track
    };
    struct Switch {
        std::uint32_t node = 0; // the slice's
        std::uint32_t tdb = 0;  // its junction
        std::int32_t tile_x = 0, tile_z = 0;
        std::uint32_t uid = 0; // its world object
    };
    struct Signal {
        std::uint32_t signal = 0; // the slice's
        std::vector<std::uint32_t> items;
    };
    std::vector<Piece> pieces;     // by Layout::tracks
    std::vector<Switch> switches;  // by Layout::switches
    std::vector<Signal> signals;   // by Layout::signals
};

struct BuildResult {
    Layout layout;
    LayoutSource source;
    Report report;
};

// Who the layout is for. The default is the station's overview (the
// author's views and pictures): columns one unit apart, the labels' room
// as a park's view takes it, the neighbours' names past the stubs' ends.
// With `unit` it is a console's own diagram (the ДСП's console of a real
// route): the columns `xscale` and the rows `yscale` units apart, so the
// lamps and the texts are small beside the track's intervals as on a
// console drawn by hand; every label — a signal's head and name, a switch's
// number, a track's — has its room at that unit and at any larger one; a
// band between two rows holds the labels of the row over it and of the row
// under it one above the other, not side by side; a neighbour's name
// stands over its stub, from the stub's outer end inward, and takes no
// width of the window.
struct BuildOptions {
    double unit = 0.0;    // px of the drawing's unit the labels have their room at; 0: the overview
    double xscale = 1.0;  // the columns apart, units
    double yscale = 1.22; // the rows apart, units
    [[nodiscard]] constexpr bool spaced() const noexcept { return unit > 0.0; }
};
// The consoles of a real route (signalling/route/route_line.cpp builds its
// stations so; dispatch's station window draws by the layout's own scale).
inline constexpr BuildOptions console_spacing{20.0, 1.5, 2.2};

// The view the label count takes: a window of `width` × `height` px with the
// layout fitted into it (the console's «по окну»), rows `yscale` apart.
struct LabelView {
    double width = 1920.0;
    double height = 1080.0;
    double yscale = 1.22; // the ДСП's console (dispatch/src/desk.cpp)
    double xscale = 1.0;  // the columns apart (a spaced layout's: BuildOptions)
    bool switch_numbers = false;
    std::optional<std::array<double, 4>> view; // a part (a park); none: the layout's
};

[[nodiscard]] BuildResult build(const Slice& slice, std::span<const Edit> edits = {}, const BuildOptions& options = {});

// The labels the console's drawing (draw.hpp) would put on this view, and
// how many of them overlap.
[[nodiscard]] LabelCount count_labels(const Layout& layout, const LabelView& view);

// A park's view: the same layout cut to the park's tracks and their throats
// (its coordinates kept: nothing jumps between the views), with a stub
// where the track leaves it toward the next park or a stretch.
[[nodiscard]] Layout park_view(const BuildResult& built, const Slice& slice, std::string_view park);

// The layout as its JSON5 file (load_layout reads it back; the keys of
// arm/demo/berezovo.layout.json5), with each object's TDB source.
[[nodiscard]] std::string write_layout(const Layout& layout, const LayoutSource* source = nullptr, std::string_view comment = {});

} // namespace openrts::diagram
