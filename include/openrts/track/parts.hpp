// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// An alignment's parts (docs/editor.md, "Parts of a curve"): its straights,
// transition curves and arcs, one after another. The map editor shows and
// edits them by themselves, and takes an alignment apart into an object
// for each and puts such objects together again. A part taken out is an
// ordinary TrackAlignment: a straight's two ends; an arc's intersection
// point with no transitions; a transition's, its arc of no length. So the
// scene's format is as it was, and at the cuts the plan, the curvature,
// the cant and the heights run on as they did.
//
// A line of laid alignments (LaidLine) is what both work on: their
// elements where they lie in the route and their heights, one after
// another, whichever way each object runs.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/scene/scene.hpp>
#include <openrts/track/alignment.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/model.hpp>

namespace openrts::track {

enum class CurvePartKind : std::uint8_t { straight, transition, arc };

struct CurvePart {
    CurvePartKind kind = CurvePartKind::straight;
    double from = 0.0, to = 0.0; // m along the alignment
    double radius = 0.0;         // m: the arc's, a transition's at its arc (0: a straight)
    int side = 0;                // the way it turns: +1 to the right
    double turn = 0.0;           // degrees, to the right positive
    double cant = 0.0;           // mm: the arc's, a transition's at its arc
    bool into = false;           // a transition into its arc (else out of it)
    // The plan's elements it is (an arc past 120 degrees may be several),
    // and the points whose curve it is (a straight: the point it runs to).
    std::size_t first = 0, last = 0;
    std::size_t first_point = 0, last_point = 0;
    [[nodiscard]] double length() const noexcept { return to - from; }
};
[[nodiscard]] std::vector<CurvePart> alignment_parts(const AlignmentPlan& plan);

// Alignments one after another in the route.
struct LaidLine {
    struct Piece {
        Element element;
        PlanPose start;
        double s = 0.0; // m along the line
        double cant_start = 0.0, cant_end = 0.0;
    };
    std::vector<Piece> pieces;
    // Its heights over the route's zero: the first at 0, the last at its length.
    std::vector<ProfilePoint> heights;
    double length = 0.0;
};
// An object's; none: its alignment has mistakes, or it is tilted.
[[nodiscard]] std::optional<LaidLine> laid_line(const TrackAlignment& alignment, const scene::Transform& transform);
[[nodiscard]] LaidLine turned_round(const LaidLine& line);
// `next` from where `line` ends (the caller looked that they meet).
void go_on(LaidLine& line, const LaidLine& next);
// A stretch of it, metres.
[[nodiscard]] LaidLine cut_line(const LaidLine& line, double from, double to);
// The heights along a stretch of a profile, from its start: the same line
// (a cut of a vertical curve is one of the same radius).
[[nodiscard]] std::vector<ProfilePoint> cut_profile(std::span<const ProfilePoint> profile, double from, double to);

// An alignment not in a scene yet: points and heights from `origin`, not turned.
struct AlignmentData {
    glm::dvec3 origin{0.0};
    std::vector<AlignmentPoint> points;
    std::vector<ProfilePoint> profile;
    // The point whose curve each piece of the line it was made of is.
    std::vector<std::size_t> point_of;
};
// The line's pieces from `first` to `last` as one alignment; none: they
// are not one (a curve past what intersection points can say), or it would
// lie more than a tenth of a millimetre off them.
[[nodiscard]] std::optional<AlignmentData> as_alignment(const LaidLine& line, std::size_t first, std::size_t last);

// ---- Taken apart, put together ----

// An object of a line: the way it runs against the line's, its metres and
// its parts of it.
struct LineObject {
    scene::ObjectId object = 0;
    bool against = false;
    double from = 0.0, to = 0.0;
    std::size_t first = 0, last = 0; // the line's pieces
};
struct ObjectLine {
    LaidLine line;
    std::vector<LineObject> objects;
};
// The objects a curve is laid of: the one asked for and, while a curve is
// cut there, the ones joined to it, to the straights either side with
// them. One alone when it is whole. None: no alignment, a line of several
// tracks, or one with mistakes.
[[nodiscard]] std::optional<ObjectLine> curve_objects(const scene::Scene& scene, scene::ObjectId object);
// These objects in the order they are joined; none: they are not joined
// one after another, each running on into the next.
[[nodiscard]] std::optional<ObjectLine> objects_line(const scene::Scene& scene, std::span<const scene::ObjectId> objects);

// ---- Edited ----

// One part's numbers: a straight's length (one at a free end), a
// transition's length, an arc's radius and cant. The straights stay on
// their lines: the curve is laid between them anew, they are as much
// longer or shorter. A curve with no straight on its free side is laid on
// from its other one, its arc turning as much (its length may be given).
struct PartEdit {
    std::optional<double> length;
    std::optional<double> radius;
    std::optional<double> cant;
};
enum class PartEditProblem : std::uint8_t {
    none,
    not_there,       // no such part
    inner_straight,  // between two curves: its length follows from them
    held,            // a straight whose end is joined to other track
    no_straight,     // a curve joined to other track with no straight there to give way
    too_short,       // a straight would be shorter than a decimetre, or a part would be gone
    no_room,         // the straights are too short for the curve
    transitions,     // the transitions turn more than the curve does
    wide_arc,        // an arc of several intersection points: its radius is theirs
};
struct EditedAlignment {
    std::vector<AlignmentPoint> points;
    std::vector<ProfilePoint> profile;
    // Where a metre of it is now: on a straight the same place, on a curve
    // the same share of its part.
    std::function<double(double)> moved;
    PartEditProblem problem = PartEditProblem::none;
    [[nodiscard]] bool ok() const noexcept { return problem == PartEditProblem::none; }
};
struct FreeEnds {
    bool start = true, end = true;
};
[[nodiscard]] EditedAlignment edit_part(std::span<const AlignmentPoint> points, std::span<const ProfilePoint> profile, std::size_t part,
                                        const PartEdit& edit, FreeEnds free = {});

// ---- What stands on the track ----

// Where a place of the track is now, and whether the path runs the other
// way there.
struct CarriedSpot {
    TrackSpot spot;
    bool turned = false;
};
using CarryTrackSpot = std::function<std::optional<CarriedSpot>(const TrackSpot&)>;
// Every object with a place on the track `moved` gives a new one for: its
// attachment, its items, its points; `before`: told of each object before
// it changes. What gets none stays as it is.
void carry_on_track(scene::Scene& scene, const CarryTrackSpot& moved, const std::function<void(scene::Object&)>& before);

} // namespace openrts::track
