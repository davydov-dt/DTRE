#pragma once

// A station's schematic diagram (docs/native-signalling-implementation.md,
// "The diagram"): tracks, switches, signals and labels on a grid, x along the
// line, y across it (up), in grid units. The builder of stage 1a computes it
// from the infrastructure; until then a layout is read from a file
// (load_layout): the АРМ's mock-ups (openrts-arm --demo) draw the made-up
// station Берёзово of the plan's screens from one.
//
// No ImGui here (openrts_diagram); the drawing is draw.hpp
// (openrts_diagram_ui).

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::diagram {

struct Point {
    double x = 0.0;
    double y = 0.0;
};

// A straight piece of track of one section (an insulated section, or a
// stretch's block section). A stretch's section next to the station is drawn
// as one arrow the way its trains run (stretch_dir +1 right, -1 left; a real
// МПЦ console, the dispatcher among the testers), not as a line.
struct TrackPiece {
    std::string section;
    Point a;
    Point b;
    int stretch_dir = 0;
};

enum class Branch : std::uint8_t { stem, plus, minus };

// A switch: its point, a point on each of its three ways, where its number
// goes, and where along its plus branch the normal position's stroke lies
// (in grid units from the point; a switch whose number faces another's sets
// it further along). other_side: its number on the other side of the point
// (its place mirrored through the point; the stroke stays), away from
// another label (the builder).
struct SwitchGlyph {
    std::string number;
    Point at;
    Point stem;
    Point plus;
    Point minus;
    float stroke_from = 0.32f;
    float stroke_to = 1.0f;
    bool other_side = false;
};

enum class SignalKind : std::uint8_t { entry, exit, block, shunt, route };

// A signal at an insulated joint. dir: the way its trains run (+1 right,
// -1 left); its micro-signal lies on the right of that way (below the track
// for +1), an entry from the wrong track on the left. lenses: top to bottom
// as on site ("ЖЗКЖБ": Ж yellow, З green, К red, Б lunar white, С blue).
// The head points the way its trains run, the name stands behind the mast;
// name_ahead: past the head instead. other_side: on the other side of its
// track than the above, away from a platform's bar there (the builder), or
// in a park's view away from another label (park_view).
struct SignalGlyph {
    std::string name;
    Point at;
    int dir = +1;
    SignalKind kind = SignalKind::exit;
    std::string lenses;
    bool wrong_track = false;
    bool name_ahead = false;
    bool other_side = false;
};

struct Label {
    std::string text;
    Point at;
    std::string section; // the section it names (a track's number, a section's name)
    bool small = false;  // a dead end's longer label ("7 (тупик)")
    bool below = false;  // a track's number under its line, not over it (a platform's bar over it)
};

struct Platform {
    Point a;
    Point b;
    std::string text;
};

// A neighbouring station past the stretch: "← Сосновка" and its line below.
struct StretchEnd {
    std::string name;
    std::string info;
    Point at;
    bool right = false; // the text's right edge at `at`
};

// The direction lamp of a stretch's track drawn by the station's edge.
struct DirectionMark {
    std::string stretch; // "left", "right"
    std::string track;   // "I", "II"
    Point at;
    int normal_dir = +1;
};

// Where the station's tracks have no overhead wire: drawn as blue strokes
// aslant beside the line (a tester 2026-12-27). A real route's from its own
// files (signalling/route_wire.hpp); a layout that says nothing: unknown.
enum class WireCover : std::uint8_t {
    unknown,
    whole, // wire everywhere
    parts, // but over Layout::bare
    none,  // the whole route has none: nothing is hatched, the legend says it once
};
struct BareLine {
    Point a;
    Point b;
};

// A route of the mock-ups (stand-in for the interlocking's, stage 1): its
// path through the grid and its switches' positions.
struct RouteDef {
    std::string name;
    bool shunting = false;
    std::vector<Point> path;
    std::vector<std::pair<std::string, Branch>> switches;
};

struct Layout {
    std::string station;
    std::vector<TrackPiece> tracks;
    std::vector<SwitchGlyph> switches;
    std::vector<SignalGlyph> signals;
    std::vector<Label> track_labels;   // track numbers over the tracks
    std::vector<Label> section_labels; // section names
    std::vector<Platform> platforms;
    std::vector<Point> buffers;        // dead ends' stops
    std::vector<StretchEnd> stretch_ends;
    std::vector<DirectionMark> direction_marks;
    WireCover wire = WireCover::unknown;
    std::vector<BareLine> bare; // straight stretches of the tracks with no wire over them, each on a piece's line
    std::vector<RouteDef> routes;
    // The whole station's window, grid units: x0, y0 (bottom), x1, y1 (top).
    double view[4] = {-3.4, -5.9, 64.2, 7.5};
    // How a console spaces it (the builder's layouts for a console of a real
    // route: builder.hpp, BuildOptions): the columns and the rows apart in the
    // drawing's units, and the unit (px) its labels have their room at. 0: the
    // console's own (columns one unit apart, its rows, any unit).
    double xscale = 0.0, yscale = 0.0, unit = 0.0;

    // Found from the above by finish() (load_layout calls it).
    struct Piece {
        std::string section;
        Point a;
        Point b;
        int stretch_dir = 0;
    };
    std::vector<Piece> pieces;  // the tracks cut at the switches' points
    std::vector<Point> joints;  // insulated joints: where two sections meet, not at a switch

    [[nodiscard]] const SwitchGlyph* find_switch(std::string_view number) const noexcept;
    [[nodiscard]] const SignalGlyph* find_signal(std::string_view name) const noexcept;
    [[nodiscard]] const RouteDef* find_route(std::string_view name) const noexcept;
    // The switch whose point is at p.
    [[nodiscard]] const SwitchGlyph* switch_at(Point p) const noexcept;
    // Which way of switch `sw` a piece from `from` (its point) towards `to` takes.
    [[nodiscard]] static Branch branch_of(const SwitchGlyph& sw, Point from, Point to) noexcept;
    // The track's direction at p (unit, x >= 0), from the pieces it lies on:
    // a joint's stroke is drawn square to it (on a crossover turned with it).
    [[nodiscard]] Point track_direction(Point p) const noexcept;
    // The middle of a section's longest piece between switches, the level
    // ones first (where its train number or timer goes).
    [[nodiscard]] std::optional<Point> section_middle(std::string_view section) const;
    // Is p on any of these paths (within tol grid units)?
    [[nodiscard]] static bool on_path(Point p, const std::vector<std::vector<Point>>& paths, double tol = 0.02) noexcept;

    // The tracks cut at the switches' points and at `extra` (the routes'
    // corners, so a piece is wholly in a route or out of it).
    [[nodiscard]] std::vector<Piece> cut(const std::vector<Point>& extra = {}) const;
    // Cuts the pieces (cut()) and finds the joints.
    void finish();
};

struct LoadResult {
    std::optional<Layout> layout;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return layout.has_value(); }
};

// A layout from its JSON5 file (arm/demo/berezovo.layout.json5 describes the
// keys), finished.
[[nodiscard]] LoadResult load_layout(const std::filesystem::path& file);
[[nodiscard]] LoadResult parse_layout(std::string_view text);

[[nodiscard]] std::optional<SignalKind> signal_kind_from(std::string_view name) noexcept;
[[nodiscard]] std::optional<Branch> branch_from(std::string_view name) noexcept;

} // namespace openrts::diagram
