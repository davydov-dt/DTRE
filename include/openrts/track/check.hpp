#pragma once

// Checking the track (docs/editor.md stage 4, part 5): the track scene's
// issues for the editor's "Issues" list, each with a place to go to and
// the objects it is about.
// - Joints past 1 mm or 0.01 degrees, one way only, or to an object not
//   there. Between two objects converted from MSTS (MstsLink) a gap up
//   to 0.2 m is the sections' imprecision (a warning); past it a break.
// - A jump of curvature with no transition curve (a curve sharper than the
//   limits' transition radius meeting a straight, at a joint or inside an
//   object), a jump of cant.
// - Past the limits (the project's settings): radius and grade by the
//   track's use (main or station), cant and the steepness of its ramp.
// - Two tracks crossing with no diamond: two objects' centre lines
//   crossing within a metre of height (a diamond is one piece whose own
//   paths cross).
// - Free ends, and two free ends near each other that are not joined.
// - An object's own: an alignment's plan, a formula's mistakes, a line's
//   issues, a piece not in the library.
// - What the converter noted where it made an alignment (TrackConversionNote).
// - The objects on the track's notes (stage 5): a kilometre post generator
//   whose pickets carry no numbers (no model with plates for them).
// The build's notes (track/build.hpp: pieces left out, track items put
// again or lost) and the terrain's holes no model covers are the
// editor's (it has the route's files). Errors: joints, crossings, the objects' own; the rest
// are warnings (a radius under the limit among them).
//
// The limits' defaults are assumptions (railwaymen gave only the
// radius of main tracks): station tracks' grade 1.5 per mille (2.5 in
// hard conditions), cant's run-out 1 mm a metre usually, 3 at most
// (told past 3).

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/scene/scene.hpp>
#include <openrts/track/network.hpp>

namespace openrts::track {

// project::TrackLimits' (the defaults the same).
struct TrackLimits {
    double min_radius_main = 300.0;    // m
    double min_radius_station = 200.0; // m
    double max_grade_main = 30.0;      // per mille
    double max_grade_station = 1.5;    // per mille
    double max_cant = 150.0;           // mm
    double max_cant_ramp = 3.0;        // mm per metre
    // A curve sharper than this meets a straight through a transition
    // curve: a jump of curvature of 1/this or more is an issue.
    double transition_radius = 3000.0; // m
    bool operator==(const TrackLimits&) const = default;
};

enum class TrackIssueKind : std::uint8_t {
    joint,          // a joint apart, bent, one way, or to nothing
    msts_joint,     // two converted objects' joint apart within 0.2 m: the MSTS sections' imprecision
    curvature_jump, // no transition curve
    cant_jump,
    limits,    // radius, grade, cant, its ramp past the limits
    crossing,  // two tracks crossing with no diamond
    free_end,  // a free end, or two near each other not joined
    shape,     // an object's own: an alignment's plan, a formula's mistakes, a line's issues
    converted, // the converter's notes
    build,     // the build's notes: pieces left out, track items put again or lost (the editor's)
    hole,      // a terrain hole no model covers (the editor's)
    track_objects, // the objects on the track's notes: a generator's pickets with no numbers
};
inline constexpr std::size_t track_issue_kind_count = 12;
// Two converted objects' joints apart up to this are the MSTS sections'
// imprecision (a warning), past it a break (an error).
inline constexpr double msts_joint_gap = 0.2; // m
// Its name for MCP ("joint", "curvature_jump", ...), and in English for
// the list (the interface translates it).
[[nodiscard]] const char* track_issue_kind_key(TrackIssueKind kind) noexcept;
[[nodiscard]] const char* track_issue_kind_name(TrackIssueKind kind) noexcept;
// A warning (the MSTS sections' imprecision, past the limits, jumps, free
// ends, the converter's and the build's notes, holes), else an error (joints,
// crossings, the objects' own).
[[nodiscard]] bool track_issue_warning(TrackIssueKind kind) noexcept;

// `message` English with "%s" for `arguments` in order (the interface
// translates the template, as the formulas' and the lines'); `where` the
// same, the part of the object it is in ("track %s" of a line; "" the
// whole object).
struct TrackIssue {
    TrackIssueKind kind = TrackIssueKind::joint;
    std::string message;
    std::vector<std::string> arguments;
    std::string where;
    std::vector<std::string> where_arguments;
    glm::dvec3 position{0.0};             // the route's metres
    std::vector<scene::ObjectId> objects; // what it is about (the first chosen by "Go to")
};
// Its text in English ("where: message").
[[nodiscard]] std::string track_issue_message(const TrackIssue& issue);

struct TrackCheck {
    std::vector<TrackIssue> issues; // by kind, in the scene's order
    std::size_t objects = 0;        // the track objects checked
    std::size_t connectors = 0;
};
[[nodiscard]] TrackCheck check_track(const scene::Scene& scene, const PieceSource& pieces, const TrackLimits& limits);

} // namespace openrts::track
