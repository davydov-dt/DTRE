// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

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
#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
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
        // A cut: no stretch past it but a way to a works or a depot (StationCut::access): drawn with no arrows.
        bool access = false;
        std::uint32_t left_out = 0; // a cut: the switch on foot right past it (signalling::StationCut::left_out), its TDB node
        // A switch: its park's junction out on the line (DerivedStation::line_junctions).
        bool line_junction = false;
        // A trap switch: which of its ways, 1 or 2 of `edges`, is the dead end it normally stands into
        // (signalling::RouteTrack::Node::trap). The drawing's shape goes by `edges`, its plus is that way.
        std::uint8_t trap = 0;
        friend bool operator==(const Node&, const Node&) = default;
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
            friend bool operator==(const Part&, const Part&) = default;
        };
        std::vector<Part> parts; // every station track on it
        friend bool operator==(const Edge&, const Edge&) = default;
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
        friend bool operator==(const Signal&, const Signal&) = default;
    };
    struct Track {
        std::string number;
        std::string park;
        std::string purpose;
        bool main = false;
        bool platform = false;
        friend bool operator==(const Track&, const Track&) = default;
    };
    // A platform of the station's (its two TDB items) along its track: drawn
    // beside the track's line (testers 2026-12-21: no platforms on the
    // consoles). The one that made one of its tracks («<станция> п.<путь>»),
    // or any other in its area, whatever its name (slice()).
    struct Platform {
        std::string text; // as written
        int track = -1;   // the station's track it lies on (-1: none of them)
        struct Span {
            std::uint32_t tdb = 0;       // a TDB vector node
            double from = 0.0, to = 0.0; // along it, from <= to
            friend bool operator==(const Span&, const Span&) = default;
        };
        std::vector<Span> spans;
        std::size_t mark = 0; // its RouteTrack mark
        // Its mark is a number in a list of the whole route's: the same platform has another once a label is put elsewhere.
        friend bool operator==(const Platform& a, const Platform& b) { return a.text == b.text && a.track == b.track && a.spans == b.spans; }
    };
    // A level crossing's road: where it meets the tracks of the route (those not of this station are passed
    // over). On a console it is drawn across them in one column where the diagram takes that (a tester,
    // 2026-12-28, on Немцово's four pieces of a road: «переезд должен быть в одну линию»). slice() leaves
    // these empty; signalling/route_crossings.hpp has them.
    struct Road {
        struct Place {
            std::uint32_t tdb = 0; // a TDB vector node
            double metres = 0.0;   // along it
            friend bool operator==(const Place&, const Place&) = default;
        };
        std::vector<Place> places;
        friend bool operator==(const Road&, const Road&) = default;
    };
    std::string station;
    std::vector<Node> nodes;
    std::vector<Edge> edges;
    std::vector<Signal> signals;
    std::vector<Track> tracks;
    std::vector<std::string> parks;
    std::vector<Platform> platforms;
    std::vector<Road> roads;
    // The same station: its diagram comes out the same.
    friend bool operator==(const Slice&, const Slice&) = default;
};

// A station of the route's derivation cut out at its entry signals.
[[nodiscard]] Slice slice(const signalling::RouteTrack& track, const signalling::DerivedStation& station);

// A stop's platform by its station's name or its own: «о.п. …», the Ukrainian
// «з.п. …», «зп. …». A stop's platform is no station's, even in its area.
[[nodiscard]] bool stop_platform(std::string_view station, std::string_view text);
// A platform mark shorter than this, metres, names a place, not a platform
// («Притомская» 2 m, «Путевой пост 912 км [нет платформы]»): drawn only where it
// made a track of the station's.
inline constexpr double shortest_platform = 8.0;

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
    std::size_t on_tracks = 0;   // signals' heads and names, switches' and tracks' numbers over a track's line
    std::size_t past_branch = 0; // switches' numbers between their plus and minus (SwitchGlyph::between) past the plus branch's first line
    double unit = 0.0;           // px per column
    double glyph = 0.0;          // px of the drawing's unit (the column's over the view's xscale)
    double track_px = 0.0;       // the track numbers' font (ImGui px, ascent to descent)
    double signal_px = 0.0;      // the signals' names'
    double switch_px = 0.0;      // the switches' numbers'
    std::vector<std::string> pairs; // the overlapping texts, "a / b" (the first few)
    // Every counted text's box and every signal's (its mast, head and name),
    // grid units: x0, y0, x1, y1, y up. Platforms keep clear of them.
    std::vector<std::array<double, 4>> boxes;
};

// Two tracks side by side on the ground (2.5-8 m apart, within 20° of each other's way) drawn
// with an empty row between them: over `metres` of them neither a line nor a platform's bar
// stands on that row (testers 2026-12-25, Краснодар-1's throat, 2 and 1: «зачем увеличил
// междупутье?»). spacing_gaps finds them on a finished layout, each pair of lines once.
struct SpacingGap {
    std::string upper, lower; // the tracks' numbers along it, "" none
    int upper_row = 0, lower_row = 0;
    int rows = 0;                // the empty rows between them, the most along it
    double metres = 0.0;         // of the lower one
    double across = 0.0;         // metres between them on the ground, the mean
    double x0 = 0.0, x1 = 0.0;   // columns
    std::uint32_t upper_edge = no_edge, lower_edge = no_edge; // the slice's edges most of it lies on
    // What keeps the row there (build with BuildOptions::explain): what the rows would pay with
    // this pair closed (near_rows.cpp, near_gap_reasons).
    enum class Why {
        unknown,   // not asked, or a piece with no row of its own (a throat's short way)
        between,   // a line stands between them elsewhere along the station (`by`)
        slip,      // a double slip's X: two rows to the line beside it
        platform,  // a platform's gap would grow, or its stretch not lie on one row
        fault,     // closed, its lines crossed, touched or left a switch the same way
        step,      // a line would step a row at a switch, dearer than the row
        farther,   // other neighbours would stand farther apart
        height,    // no room: the lowest or the highest row
        worse,     // its drawing was no better: NearGaps::result
        apart,     // on one row or a row apart by the rows: a dead end or a branch placed after them
    };
    Why why = Why::unknown;
    std::string by; // the track or the switches of the line that keeps it
};
inline constexpr double shortest_gap = 30.0; // metres: a shorter one is a throat's own step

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
    std::size_t back_switches = 0;   // a switch a line comes to by a slant, one of its ways going back down beside it
    std::vector<std::string> bad_switch_numbers; // their numbers
    // Each overlap (at most 8): the two lines' ends (switch numbers, «end», «cut»)
    // and where they touch on the grid, «41-43 / 25-27 at 120,31», for checks.
    std::vector<std::string> overlap_places;
    std::size_t orientation_conflicts = 0;
    std::size_t dropped_relations = 0;
    std::size_t dropped_constraints = 0;
    std::size_t edits_applied = 0, edits_lost = 0;
    int columns = 0, rows = 0;
    double s_residual_max = 0.0; // metres
    double milliseconds = 0.0;
    LabelCount whole; // the whole station at 1920 × 1080
    // The finished drawing's last solution (build.cpp): 2 the labels off the platforms' bars and
    // every track at the station's scale, 1 the tracks' lengths alone, 0 neither (either adds a
    // fault, or on a console labels over one another in its window: whole's count); that count on
    // a console before it and after (0 for an overview: its labels hide by the zoom).
    int last_pass = 0;
    std::size_t labels_before_last = 0, labels_last = 0;
    // The rows' second way (lines that may step a row at a dead end's tail
    // or a piece that curves away, build.cpp): what decided it, for checks.
    struct SoftRows {
        enum class Result {
            not_tried,
            no_links,    // no tail or curve to leave unjoined
            taller,      // more rows than the first way, by more than one
            not_closer,  // its rows no closer between neighbours (energy)
            more_faults, // its drawing has more extra crossings, bad switches or overlaps
            more_labels, // a console's: its drawing has more labels over one another in its window
            kept,
        };
        Result result = Result::not_tried;
        std::size_t links = 0;    // tails and curves left unjoined
        std::size_t rejoined = 0; // joined again: the line stepped more than its limit there
        int step = 0;             // the most rows a line steps
        int rows = 0, rows_whole = 0;
        // Σ over the relations of (empty rows between the two)² / (1 + metres across / 6)².
        double energy = 0.0, energy_whole = 0.0;
        bool from_top = false;        // its rows seeded from the top (rows.cpp)
        std::size_t block_moves = 0;  // blocks of units moved a row (rows.cpp)
        std::size_t extra = 0, bad = 0, overlaps = 0;                   // its drawing's
        std::size_t extra_whole = 0, bad_whole = 0, overlaps_whole = 0; // the first way's
        std::vector<std::string> overlap_places;                       // its drawing's (Report's)
        std::size_t labels = 0, labels_whole = 0; // a console's labels over one another: its drawing's, the first way's
    };
    SoftRows soft_rows;
    // The platforms' gaps (a platform's line and the next line on its side) over two rows on the
    // rows of the way kept (rows.cpp, close_platform_gaps; build.cpp): how many, the blocks of
    // units moved a row to close them, how many left over two rows; and what decided the drawing
    // on the rows so moved, for checks.
    struct PlatformGaps {
        enum class Result {
            none,         // no gap over two rows, or no block to move
            kept,
            more_faults,  // its drawing has more extra crossings, bad switches or overlaps
            more_labels,  // a console's: its drawing has more labels over one another in its window
            lengths_lost, // its last pass took back what the drawing's kept (Report::last_pass)
            no_closer,    // island_gaps': its rows leave as many islands over one row as the drawing's
        };
        Result result = Result::none;
        std::size_t wide = 0, moves = 0, left = 0;
    };
    PlatformGaps platform_gaps;
    // The same for the islands' gaps over one row (the platforms facing each other from both
    // lines; testers 2026-12-24: the islands narrow, their two lines a row apart where that
    // holds): the rows moved so, the other platforms' gaps two rows at most as above; kept where
    // they leave fewer islands over one row and its drawing is no worse than the one
    // platform_gaps left.
    PlatformGaps island_gaps;
    // The empty rows between near neighbours (near_rows.cpp, close_near_gaps; build.cpp): the
    // pairs of lines with one on the drawing before (spacing_gaps) and their metres, the same
    // left; the moves of a row that closed them, the lines' steps at switches, the drawings
    // tried; and what decided the last one.
    struct NearGaps {
        enum class Result {
            none,          // no such pair, or nothing to move
            kept,
            more_faults,   // its drawing has more extra crossings, bad switches or overlaps
            more_labels,   // a console's: its drawing has more labels over one another in its window
            lengths_lost,  // its last pass took back what the drawing's kept (Report::last_pass)
            wider_islands, // more of its islands over one row
            no_closer,     // no fewer metres of near neighbours with an empty row between them
        };
        Result result = Result::none;
        std::size_t wide = 0, left = 0;
        double metres = 0.0, metres_left = 0.0;
        std::size_t moves = 0, steps = 0, tries = 0;
        std::vector<SpacingGap> gaps; // the ones left, each with why (BuildOptions::explain)
    };
    NearGaps near_gaps;
    // The main tracks straight over the switches they pass and on one row through the station where
    // that can be (a dispatcher among the testers, 2026-12-27: «Сверху 1 и 2 главные пути изломаны…
    // Это нормально… а вот стрелками и по стрелкам ломать нельзя!!!»; main_lines.cpp, near_rows.cpp's
    // straighten_mains, rows.cpp's choose_drawing): the lines through the station found, the rows they stepped on the drawing
    // before and step on this one, its rows before and now, the drawings tried, what decided the last.
    struct MainLines {
        enum class Result {
            none,       // no such line, or they step nowhere
            kept,
            more_faults, // its drawing has more extra crossings, bad switches or overlaps
            no_straighter,
        };
        Result result = Result::none;
        std::size_t lines = 0, steps = 0, steps_left = 0, tries = 0;
        std::size_t turns = 0; // the places where one turns at a switch it passes: none, but where there is no room
        std::vector<std::string> turns_at; // those switches
        int rows = 0, rows_now = 0;
        std::size_t labels = 0, labels_now = 0; // a console's: its labels over one another in its window
        std::vector<std::vector<std::string>> tracks; // each line's tracks, by number, in order
    };
    MainLines main_lines;
    // The ways that climbed higher than they had to (a dispatcher among the testers, 2026-12-27, on
    // Околицы's 67-73: «зачем такое корыто»; near_rows.cpp, close_climbs): the rows climbed over one, over
    // all the ways between the lines, on the drawing before and on this one; the drawings tried, what
    // decided the last.
    struct Climbs {
        enum class Result {
            none, // no such way, or nothing to move
            kept,
            more_faults,   // its drawing has more extra crossings, bad switches or overlaps
            more_labels,   // a console's: its drawing has more labels over one another in its window
            wider_islands, // more of its islands over one row
            farther,       // more metres of near neighbours with an empty row between them
            no_lower,
        };
        Result result = Result::none;
        std::size_t rows = 0, rows_left = 0, tries = 0;
        std::size_t humps = 0; // of a line that goes up and comes back by its straight ways, or down
    };
    Climbs climbs;
    // The ladders of switches, each sending a track off to one side, three switches or more (testers
    // 2026-12-28, Краснодар-1's tracks 7-12 «ёлочкой», «как у 13–18»; streets.cpp, near_rows.cpp's
    // straighten_streets): the ones found on the rows drawn before, of them already one slanting line, the
    // ones on this drawing; the drawings tried, what decided the last.
    struct Streets {
        enum class Result {
            none,          // no ladder, or all of them drawn so already
            kept,
            no_room,       // what is above what leaves none for one
            more_faults,   // its drawing has more extra crossings, bad switches or overlaps, a main line's step or turn more
            more_labels,   // a console's: its drawing has more labels over one another in its window, or over lamps
            wider_islands, // more of its islands over one row
            dearer,        // its rows cost more (near_rows.cpp, rows_cost)
        };
        Result result = Result::none;
        std::size_t found = 0, before = 0, straight = 0, tries = 0;
        struct Ladder {
            std::string switches; // their numbers, «37-39-45»
            std::size_t count = 0, on_line = 0; // of them, on one line up to its last one
        };
        std::vector<Ladder> ladders;
    };
    Streets streets;
    // The double slips and which of their two lines is level (a dispatcher among the testers, 2026-12-28,
    // on Околицы's 24/26/32/34: held by track 65 it took the way from 42 up four rows; build.cpp): `better`
    // of them would have their rows cost less turned, the drawings tried so, the slips turned on this one.
    struct Slips {
        std::size_t found = 0, better = 0, tries = 0, turned = 0;
    };
    Slips slips;
    // A console's: the level crossings over two tracks and more (Slice::roads), those whose road is one
    // straight line over all of them, whether the drawing with those columns was kept (columns.cpp).
    struct Roads {
        std::size_t found = 0, straight = 0;
        bool kept = false;
    };
    Roads roads;
    // A console's: the groups of signals that stand abreast before a throat, those drawn in one column, before
    // the rule and with it, whether the drawing with those columns was kept (columns.cpp).
    struct Abreast {
        std::size_t found = 0, before = 0, straight = 0;
        bool kept = false;
    };
    Abreast abreast;
    // A console's: the lines whose throat's switch and signals stand by the switch the line comes from on the ground
    // and many rows away from it on the drawing, those drawn by it (rows.cpp, low_throats).
    struct LowThroats {
        std::size_t found = 0, drawn = 0;
    };
    LowThroats low_throats;
    // A console's: the scissors crossovers' switches off the row of their track's other one there, those drawn on it
    // (rows.cpp, bent_scissors).
    struct ScissorsTracks {
        std::size_t found = 0, tries = 0, drawn = 0;
    };
    ScissorsTracks scissors;
    // A console's: the switches with a way going back (back_switches) whose line runs straight on over them on the
    // ground, those the line is level over now (near_rows.cpp, straight_ways).
    struct StraightWays {
        std::size_t found = 0, tries = 0, level = 0;
        std::vector<std::string> switches; // of the ones found
    };
    StraightWays straight_ways;
    // What the drawing took, all the ones tried for it together (build.cpp): the same on any PC, busy or not, so
    // that a test sees it grow. The drawings side by side (the slips' and the slants' ways), the tries of rows laid
    // out for them, the solutions of the columns, the constraints looked at for those, the labels measured.
    struct Effort {
        std::size_t drawings = 0, layouts = 0, solutions = 0, constraints = 0, labels = 0;
    };
    Effort effort;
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
    // By Slice::platforms: the side of its track the ground puts it on (+1 left of the way
    // the station's columns run, drawn above its line; -1 below; 0 the ground does not tell:
    // room on neither side, or the same on both).
    std::vector<int> platform_sides;
};

// A platform's bar (dispatchers 2026-12-24, «на схеме 3, 4 путь без платформ»: a thin bar
// alone in the middle of a gap of two rows read as nobody's): its edge by its track's line
// platform_margin of a row off it, so that it reads as that track's. A side platform's bar
// platform_bar thick. An island's island_bar thick whatever its gap (testers 2026-12-24:
// «слишком широкие платформы получились посередине, сделай их более узкими, это же
// схематичное изображение»): in a gap of one row (close_platform_gaps brings its two lines a
// row apart where it can) its edges that margin off each line, in a gap of two in the middle.
inline constexpr double platform_margin = 0.22;
inline constexpr double platform_bar = 0.4;
inline constexpr double island_bar = 1.0 - 2.0 * platform_margin;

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
    bool explain = false; // the empty rows left between near neighbours, each with why (Report::NearGaps::gaps)
    const std::atomic<bool>* cancel = nullptr; // set by whoever waits for it (a big station takes seconds): build() throws Cancelled
    [[nodiscard]] constexpr bool spaced() const noexcept { return unit > 0.0; }
};
struct Cancelled : std::runtime_error {
    Cancelled() : std::runtime_error("the drawing was cancelled") {}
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

// The empty rows between near neighbours on a layout of the slice (SpacingGap), left to right.
[[nodiscard]] std::vector<SpacingGap> spacing_gaps(const Slice& slice, const Layout& layout, const LayoutSource& source);

// Each platform of the slice as its layout draws it (dispatchers 2026-12-24, «проверь платформы
// везде»): its length on its track's level pieces (its metres on each piece's own columns per
// metre), and of that the columns a bar beside the piece covers on the side the ground puts it
// (LayoutSource::platform_sides; where the ground does not tell, the side it is drawn on): the
// bar wholly on that side, no other level line between, its near edge platform_margin of a row
// off the line at most (and 0.03 for rounding), or an island's bar in the middle between the line
// and the next level line on that side, two rows off at most (in the middle within 0.03). Drawn
// when that covers 3/4 of its length at least.
struct PlatformCheck {
    enum class Fault {
        none,
        missing,    // no bar beside it on either side (or its track on no level piece of the drawing)
        wrong_side, // its bars beside it on the other side
        off_line,   // its bars on its side, farther off its line than the margin (and not an island's in the middle)
        short_bar,  // less than 3/4 of its length beside it
    };
    std::size_t platform = 0; // Slice::platforms
    Fault fault = Fault::none;
    int side = 0;      // the ground's: +1 above its line, -1 below, 0 not told
    double want = 0.0; // its length on its track's level pieces, columns
    double drawn = 0.0; // of that, beside it on its side within the margin
    double any = 0.0;   // of that, beside it on its side at any offset (within 2.5 rows)
    double nearest = -1.0; // the nearest bar beside it on its side: its near edge off the line, rows (-1: none)
};
[[nodiscard]] std::vector<PlatformCheck> check_platforms(const Slice& slice, const BuildResult& built);
[[nodiscard]] const char* to_string(PlatformCheck::Fault fault);

// The labels the console's drawing (draw.hpp) would put on this view, and
// how many of them overlap.
[[nodiscard]] LabelCount count_labels(const Layout& layout, const LabelView& view);

// A park's view: the same layout cut to the park's tracks and their throats
// (its coordinates kept: nothing jumps between the views), with a stub
// where the track leaves it toward the next park or a stretch. A track's
// number in a clash slides along its line, a signal's name in a clash goes
// to the other side of its line, where the view has fewer overlaps so.
[[nodiscard]] Layout park_view(const BuildResult& built, const Slice& slice, std::string_view park);

// The layout as its JSON5 file (load_layout reads it back; the keys of
// arm/demo/berezovo.layout.json5), with each object's TDB source.
[[nodiscard]] std::string write_layout(const Layout& layout, const LayoutSource* source = nullptr, std::string_view comment = {});

} // namespace openrts::diagram
