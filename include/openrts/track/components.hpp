// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The track's components (docs/editor.md, stage 4): the objects of the
// route's track scene, Scenes/track.scene.json5, in the route's metres
// (x = tile x * 2048 + the tile's x, z likewise, y the height).
//
// - TrackPiece: ready geometry from the library (a .trackpiece.json5, or a
//   tsection.dat TrackShape for a converted TrackObj), placed by the
//   object's Transform.
// - TrackAlignment: free drawing, a chain of intersection points with a
//   vertical profile and cant (alignment.hpp), in the object's space.
// - TrackFormula: a stretch given by formulas of the distance along it
//   (formula.hpp), from the object's origin along its +z.
// - TrackBundle: beside an alignment or a formula, makes it the axis of a
//   line of 2-4 tracks (bundle.hpp).
// - TrackConversionNote: what the converter found where it made an
//   alignment of an RTS route's track (its data did not fit).
// - `use`: a main track or a station track, for the checks' limits
//   (check.hpp).
// - Joints: each connector keeps its neighbour, an ObjectRef and the
//   neighbour's connector number. There are no node objects; a free end is
//   built into an end node.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <glm/vec2.hpp>

#include <openrts/scene/scene.hpp>

namespace openrts::track {

struct TrackJoint;
struct TrackPiece;
struct AlignmentPoint;
struct ProfilePoint;
struct TrackAlignment;
struct TrackFormula;
struct BundleSpacing;
struct BundleTrack;
struct BundleCrossover;
struct TrackBundle;
struct TrackConversionNote;
void describe(reflect::Type<TrackJoint>& type);
void describe(reflect::Type<TrackPiece>& type);
void describe(reflect::Type<AlignmentPoint>& type);
void describe(reflect::Type<ProfilePoint>& type);
void describe(reflect::Type<TrackAlignment>& type);
void describe(reflect::Type<TrackFormula>& type);
void describe(reflect::Type<BundleSpacing>& type);
void describe(reflect::Type<BundleTrack>& type);
void describe(reflect::Type<BundleCrossover>& type);
void describe(reflect::Type<TrackBundle>& type);
void describe(reflect::Type<TrackConversionNote>& type);

// A main track (running lines, a station's main tracks) or a station track:
// their limits of radius and grade differ (the project's settings).
enum class TrackUse : std::uint8_t { main, station };

// A connector's neighbour: its object and its connector's number (a
// piece's in its definition's order; an alignment's 0 its start, 1 its
// end). Object 0: a free end.
struct TrackJoint {
    reflect::ObjectRef object;
    std::uint32_t connector = 0;
    [[nodiscard]] bool joined() const noexcept { return object.id != 0; }
    bool operator==(const TrackJoint&) const = default;
};

// A piece from the library: its definition's file, or for a converted
// TrackObj its tsection.dat TrackShape (`msts_shape`, `piece` empty).
// `joints`: one per connector of its definition.
// `mirrored`: the piece as its mirror image across its own z axis (a left
// turnout of a right one); the build makes the mirrored shape itself, the
// game draws it by its paths (a model's mirror is not drawn yet).
// `by_hand`: this turnout is thrown by hand, whatever its piece says
// (TrackPieceDefinition::by_hand): the build gives it a shape of the
// route's own too, the model stays the piece's.
struct TrackPiece final : scene::ComponentOf<TrackPiece> {
    reflect::AssetPath piece;
    std::optional<std::uint32_t> msts_shape;
    std::vector<TrackJoint> joints;
    TrackUse use = TrackUse::main;
    bool mirrored = false;
    bool by_hand = false;
};

// An intersection point in the object's space (x, z): its radius (0: a
// corner), the transition curves' lengths into and out of its arc, its
// cant (mm). The first and the last points are the ends.
struct AlignmentPoint {
    glm::dvec2 position{0.0};
    double radius = 0.0;
    double transition_in = 0.0;
    double transition_out = 0.0;
    float cant = 0.0f;
    bool operator==(const AlignmentPoint&) const = default;
};

// A point of the vertical profile: its chainage along the alignment (m),
// its height above the object's origin (m), its vertical curve's radius
// (0: none).
struct ProfilePoint {
    double chainage = 0.0;
    double height = 0.0;
    double radius = 0.0;
    bool operator==(const ProfilePoint&) const = default;
};

struct TrackAlignment final : scene::ComponentOf<TrackAlignment> {
    std::vector<AlignmentPoint> points;
    std::vector<ProfilePoint> profile;
    TrackJoint start;
    TrackJoint end;
    TrackUse use = TrackUse::main;
};

// A stretch given by formulas (docs/editor.md stage 4, "The section
// generator"): one-line Luau expressions of s (metres along it, 0..length)
// and L (its length) with `math`:
// - its curvature k(s), 1/m, positive to the LEFT (as the formulas are
//   written; the rest of the track has right positive), or with
//   `by_radius` its radius R(s), m, positive to the left, 0 straight;
// - its cant h(s), mm;
// - its grade i(s), per mille; empty: from grade_start to grade_end in a
//   straight line (its neighbours' grades, set when it is joined).
// It starts at the object's origin heading along its +z (the Transform
// turns it), its heights above the origin. `preset`: the preset that
// filled it in ("" none), shown in the tool.
struct TrackFormula final : scene::ComponentOf<TrackFormula> {
    double length = 100.0;
    bool by_radius = false;
    std::string curvature = "0";
    std::string cant = "0";
    std::string grade;
    double grade_start = 0.0; // per mille
    double grade_end = 0.0;
    std::string preset;
    TrackJoint start;
    TrackJoint end;
    TrackUse use = TrackUse::main;
};

// A line of several tracks (docs/editor.md stage 4, "Lines of several
// tracks"): beside the object's TrackAlignment or TrackFormula, its axis.
// The tracks are numbered from the left looking along the axis; each lies
// at its offset from the axis, the gaps between neighbours given at
// chainage points.

// Which line is the axis: one of the tracks, or the middle between the
// outer two.
enum class BundleAxis : std::uint8_t { track_1, track_2, track_3, track_4, middle };
// How a gap changes to a point's: a reverse S of two arcs, or a cosine.
enum class SpacingChange : std::uint8_t { arcs, cosine };

// From `chainage` (m along the axis) on, the gaps between tracks 1-2, 2-3,
// 3-4 (m, centre to centre); reached over `length` before it from the
// point before's (0: at once). Before the first point, the first one's.
struct BundleSpacing {
    double chainage = 0.0;
    double gap_1 = 4.1;
    double gap_2 = 4.1;
    double gap_3 = 4.1;
    double length = 0.0;
    SpacingChange change = SpacingChange::arcs;
    bool operator==(const BundleSpacing&) const = default;
};

// One track: its own cant (mm; none: the axis's) and the joints of its
// ends (the line's connectors: track n's start 2n, its end 2n + 1).
struct BundleTrack {
    std::optional<float> cant;
    TrackJoint start;
    TrackJoint end;
    TrackUse use = TrackUse::main;
    bool operator==(const BundleTrack&) const = default;
};

// A crossover from the library (a tsection.dat TrackShape) between track
// `between` and the next (1-based), starting at `chainage` along the axis;
// the gap there is held at its own, the two tracks cut by it.
struct BundleCrossover {
    double chainage = 0.0;
    std::uint32_t between = 1;
    std::uint32_t msts_shape = 0;
    bool operator==(const BundleCrossover&) const = default;
};

struct TrackBundle final : scene::ComponentOf<TrackBundle> {
    BundleAxis axis = BundleAxis::middle;
    std::vector<BundleTrack> tracks; // 2-4, from the left
    std::vector<BundleSpacing> spacing; // none: 4.1 m
    std::vector<BundleCrossover> crossovers;
};

// What the converter found where it made an alignment of an RTS route's
// TDB sections instead of their world object (convert.hpp): the object
// missing, its TrackShape unknown, or the sections `distance` m off its
// paths. The checks list it.
enum class ConversionNoteKind : std::uint8_t { missing_object, unknown_shape, off_object };
struct TrackConversionNote final : scene::ComponentOf<TrackConversionNote> {
    ConversionNoteKind kind = ConversionNoteKind::off_object;
    std::uint32_t tdb_node = 0;
    std::uint32_t uid = 0;   // the world object's (its tile is where it lies)
    std::uint32_t shape = 0; // unknown_shape: the TrackShape
    double distance = 0.0;   // off_object: m
};

// TrackPiece, TrackAlignment, TrackFormula, TrackBundle,
// TrackConversionNote and the objects on the track's (items.hpp); assets'
// world registry has them.
void register_track_components(scene::Registry& registry);

} // namespace openrts::track
