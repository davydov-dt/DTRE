// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The Track tool's aids (docs/editor.md, "Track tools": the players'
// suggestion of 2026-12-22), a row of three buttons in the Track window
// and their MCP tools:
// - a ruler: the distance between two points, landing on the track's
//   points (its ends and joints, its curves' starts and ends, an
//   alignment's corners, the axis), along the track too when both are on
//   one run of it;
// - a track beside a laid one at a given spacing, left or right of the
//   way from a place on it to another: an alignment of its own, its curves
//   about the laid one's centres;
// - a curve between two laid straights: transitions and an arc of the
//   radius, the lengths and the cant given between their free ends, each
//   straight lengthened to it or (an alignment's) shortened; between two
//   lines of several tracks a line as they are; the tracks beside both
//   straights joined by a second curve at once; laid whole or in parts
//   (track_parts.hpp).
// What each would make is shown in the Edit picture before it is made; a
// track made is one step of the undo. The Track tool's own files are not
// touched but for the window's hook (TrackTools::more_ui).

#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/track/alignment.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/bundle.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/network.hpp>

#include "fill_row.hpp"
#include "track_tools.hpp"

#include <imgui.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

namespace openrts::editor {

class TerrainTools;

// The ruler

// What a ruler's point landed on.
enum class RulerSnap : std::uint8_t {
    ground, // nothing: the place itself
    track,  // the track's axis
    joint,  // a track's end or a joint
    curve,  // a curve's start or end, a transition's
    corner, // an alignment's intersection point
};
struct RulerPoint {
    glm::dvec3 at{0.0}; // route metres
    RulerSnap snap = RulerSnap::ground;
};

struct RulerMeasure {
    double plan = 0.0;    // m, in plan
    double rise = 0.0;    // m, the second above the first
    double slope = 0.0;   // m, through the air
    double grade = 0.0;   // per mille, the second above the first
    double heading = 0.0; // degrees from north towards east, the first to the second
    std::optional<double> along; // m along the track, both on one run of it
};
[[nodiscard]] RulerMeasure measure(const glm::dvec3& a, const glm::dvec3& b);

// The track's points a ruler lands on, made once for the track as it is.
struct TrackMarks {
    struct Mark {
        glm::dvec3 at{0.0};
        RulerSnap snap = RulerSnap::joint;
    };
    std::vector<Mark> marks;
};
[[nodiscard]] TrackMarks track_marks(const scene::Scene& track_scene, const track::PieceSource& pieces);
// A place as the ruler takes it: the nearest mark within `reach` metres in
// plan, else the track's axis within it, else the place itself.
[[nodiscard]] RulerPoint ruler_point(const TrackMarks& marks, const track::TrackPathIndex& index, const glm::dvec3& at, double reach);
// The metres along the track between two points on its axis (within 5 cm
// of it), across the joints, through switches the straighter way; none:
// one is off the track, or they are not on one run of it.
[[nodiscard]] std::optional<double> along_track(const scene::Scene& track_scene, const track::PieceSource& pieces, const track::TrackPathIndex& index,
                                                const glm::dvec3& a, const glm::dvec3& b);

// A new alignment's object: where it starts, its points and profile from
// there (as track::DrawnAlignment's).
struct NewAlignment {
    glm::dvec3 origin{0.0};
    std::vector<track::AlignmentPoint> points;
    std::vector<track::ProfilePoint> profile;
    track::TrackUse use = track::TrackUse::main;
    // It is the axis of a line of several tracks.
    std::optional<track::BundleFields> tracks;
};

// A track beside

struct BesideSettings {
    double gap = track::bundle_default_gap; // m between the axes
    bool left = false;                      // of the way from the first place to the second
};
inline constexpr double beside_least_gap = 1.0, beside_most_gap = 100.0;

struct BesidePlan {
    NewAlignment made;
    std::vector<glm::dvec3> line; // for the picture
    double length = 0.0;          // m, the new track's
    double sharpest = 0.0;        // m, its smallest radius (0: straight all along)
    double deviation = 0.0;       // m, its farthest from the exact offset
    // Fitted with arcs (within half a millimetre, 3 cm where the laid
    // track turns at a point); false: its curves kept
    // curves (each with its radius and transitions).
    bool fitted = false;
    std::string error;            // in the interface's language
    [[nodiscard]] bool ok() const noexcept { return error.empty() && made.points.size() >= 2; }
};
// Beside the run from `from` to `to` (its metres): where the run is
// straights and plain curves between them, each curve stays a curve (an
// arc about the laid one's centre, its radius less or more by the gap, its
// transitions shorter or longer to match; along a transition the spacing
// is off by millimetres); other track is fitted with arcs.
[[nodiscard]] BesidePlan plan_beside(const scene::Scene& track_scene, const track::PieceSource& pieces, const TrackRun& run, double from, double to,
                                     const BesideSettings& settings);

// A curve between two straights

enum class SecondTrack : std::uint8_t { none, left, right };

struct CurveSettings {
    double radius = 600.0;    // m
    double transition = 80.0; // m, into the arc
    // Out of it; none: as into it.
    std::optional<double> transition_out;
    double vertical_radius = 5000.0; // m, where the grade changes
    double cant = 0.0;               // mm: the arc's outer rail, run out along the transitions
    bool in_parts = false;           // laid as a track for each part
    // The tracks beside both straights joined too, on this side of the way
    // from the first to the second, `second_gap` m apart in the curve (0:
    // as they are beside the first straight).
    SecondTrack second = SecondTrack::none;
    double second_gap = 0.0;
};
inline constexpr double curve_least_radius = 10.0, curve_most_radius = 100000.0, curve_most_transition = 1000.0, curve_most_cant = 300.0;

// A straight's end toward the corner.
struct StraightEnd {
    scene::ObjectId object = 0;
    std::uint32_t connector = 0;
    track::Connector end;   // heading out of the object, toward the corner
    bool alignment = false; // an alignment's end: it can be shortened
    bool at_start = false;  // its start (its first point)
    // A line's of several tracks: the end is its axis's; the gaps between
    // its tracks from the left, looking toward the corner.
    std::vector<double> gaps;
    double room = 0.0;      // m it can be shortened by
    track::TrackUse use = track::TrackUse::main;
};

struct CurvePlan {
    glm::dvec3 corner{0.0};                         // where the straights cross
    double turn = 0.0;                              // degrees, to the right positive
    double tangent_in = 0.0, tangent_out = 0.0;     // m, from the corner to the curve's ends
    double length = 0.0, arc = 0.0;                 // m: the curve, its arc
    double change_first = 0.0, change_second = 0.0; // m: each straight lengthened (+) or shortened (-)
    StraightEnd first, second;
    NewAlignment made;
    double run_out = 0.0; // mm per metre: the cant's steepest
    std::vector<glm::dvec3> line; // for the picture: the new track
    std::vector<std::vector<glm::dvec3>> more_lines; // a line's other tracks, the second track
    // How far the tracks beside both straights are, by side (none: there is
    // no such track); the second track's curve when it is asked for.
    std::optional<double> beside_left, beside_right;
    std::vector<CurvePlan> beside; // none or one
    bool in_parts = false;
    std::string error;            // in the interface's language
    [[nodiscard]] bool ok() const noexcept { return error.empty() && made.points.size() >= 2; }
};
// Between the straights the two places are on (each straight to its free
// end on the corner's side). `index`: the scene's paths, to find the tracks
// beside them (none: not looked for).
[[nodiscard]] CurvePlan plan_curve(const scene::Scene& track_scene, const track::PieceSource& pieces, const track::TrackPlaceFound& first,
                                   const track::TrackPlaceFound& second, const CurveSettings& settings,
                                   const track::TrackPathIndex* index = nullptr);

enum class TrackAid : std::uint8_t { none, ruler, beside, curve };

// What the host tells it each frame.
struct TrackAidsFrame {
    const FrameState* frame = nullptr;
    const Bridge* bridge = nullptr;
    World* world = nullptr;
    Tab tab = Tab::edit;
    Tool tool = Tool::select;
    // The ground as the editor has it (a ruler's point given without a height).
    TerrainTools* terrain = nullptr;
};

class TrackAids {
public:
    // Its buttons go into the Track window of `tools`.
    explicit TrackAids(TrackTools& tools);
    ~TrackAids();
    TrackAids(const TrackAids&) = delete;
    TrackAids& operator=(const TrackAids&) = delete;

    void update(const TrackAidsFrame& frame);
    // The Edit picture's part; armed: the clicks are its own (the Track
    // tool's laying waits).
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered);
    [[nodiscard]] bool armed() const noexcept { return aid_ != TrackAid::none && frame_.tool == Tool::track && frame_.tab == Tab::edit; }
    [[nodiscard]] bool has_mouse() const noexcept { return has_mouse_; }
    // Enter: what is shown made; Backspace: the last place taken back.
    void shortcuts(bool picture);
    // Esc: what was begun dropped, else the aid put down (true: it took the key).
    bool escape();

    [[nodiscard]] core::json5::Value settings_json() const;
    void load_settings(const core::json5::Value& value);
    void add_tools(mcp::Endpoint& endpoint);

    // The work itself (the picture, MCP, the tests).
    void arm(TrackAid aid);
    // The aid taken up with its two places as after the clicks (MCP's
    // preview): seen in the Edit picture, Enter there makes it. Nothing
    // unless the Track tool is chosen on the Edit tab.
    void show(TrackAid aid, const glm::dvec3& first, const glm::dvec3& second, double reach = 2.0);
    // "Track beside" taken up over a laid curve, whole: the next time the
    // Track tool has the picture.
    // One: with the curve it is a part of; several: from the first to the last.
    void beside_of(std::vector<ObjectKey> tracks) { wanted_beside_ = std::move(tracks); }
    [[nodiscard]] TrackAid aid() const noexcept { return aid_; }
    // For the tool's line: what the aid waits for ("" none is on).
    [[nodiscard]] std::string status() const;
    // A point as the ruler takes it (`reach` 0: the place itself), and two measured.
    [[nodiscard]] RulerPoint ruler_at(const glm::dvec3& place, double reach);
    [[nodiscard]] RulerMeasure measured(const RulerPoint& a, const RulerPoint& b);
    // A track beside the track from the place nearest `from` to that
    // nearest `to` (within 30 m of each).
    [[nodiscard]] BesidePlan beside(const glm::dvec3& from, const glm::dvec3& to, const BesideSettings& settings);
    [[nodiscard]] CurvePlan curve(const glm::dvec3& first, const glm::dvec3& second, const CurveSettings& settings);
    // Made: one step of the undo, joined to the free ends it meets.
    TrackLaid lay_beside(const BesidePlan& plan, const std::string& name);
    TrackLaid lay_curve(const CurvePlan& plan, const std::string& name);

    BesideSettings beside_settings;
    CurveSettings curve_settings;

private:
    TrackTools& tools_;
    TrackAidsFrame frame_;
    TrackAid aid_ = TrackAid::none;
    TrackMode seen_mode_ = TrackMode::piece;
    bool has_mouse_ = false;
    std::optional<glm::dvec3> cursor_;
    std::string last_result_;
    // The track as it is: its paths, its marks.
    track::TrackPathIndex index_;
    TrackMarks marks_;
    std::uint64_t seen_ = 0;
    // The ruler's points.
    std::optional<RulerPoint> ruler_a_, ruler_b_;
    std::optional<RulerMeasure> ruler_result_;
    // A track beside: from a place on the track along its run to another.
    std::optional<track::TrackSpot> beside_start_;
    TrackRun beside_run_;
    std::optional<double> beside_end_;
    BesidePlan beside_shown_;
    std::string beside_key_;
    std::vector<ObjectKey> wanted_beside_;
    // A curve: its two straights; the one laid last.
    std::optional<track::TrackPlaceFound> curve_first_, curve_second_;
    std::vector<ObjectKey> curve_laid_;
    CurvePlan curve_shown_;
    std::string curve_key_;

    void ui();
    void refresh();
    void reset(TrackAid aid);
    [[nodiscard]] bool begun() const noexcept;
    void place_shown();
    void take_back();
    [[nodiscard]] const scene::Scene* track_scene() const;
    [[nodiscard]] CurveSettings curve_now() const;
    TrackLaid lay(const NewAlignment& made, const std::string& name, bool commit);
    void curve_ui();
    void take_beside_of(const std::vector<ObjectKey>& tracks);
    const BesidePlan& beside_plan(double to);
    const CurvePlan& curve_plan(const track::TrackPlaceFound& second);
    void ruler_in_picture(ImVec2 pos, ImVec2 size, bool clicked, double metres_per_pixel);
    void beside_in_picture(ImVec2 pos, ImVec2 size, bool clicked, double metres_per_pixel);
    void curve_in_picture(ImVec2 pos, ImVec2 size, bool clicked, double metres_per_pixel);
    [[nodiscard]] std::optional<ImVec2> on_screen(const glm::dvec3& route, ImVec2 pos, ImVec2 size) const;
    void line_in_picture(const std::vector<glm::dvec3>& line, ImVec2 pos, ImVec2 size, ImU32 colour, float width) const;
};

} // namespace openrts::editor
