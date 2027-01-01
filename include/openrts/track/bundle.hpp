// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Lines of several tracks (docs/editor.md stage 4, part 4): a TrackBundle
// beside an alignment's or a formula's object lays 2-4 tracks along it as
// its axis. Each track lies at its offset from the axis: the gaps between
// neighbours from the spacing points, changed over a length by a reverse S
// of two arcs or a cosine. Crossovers from the library go between
// neighbours by chainage: a crossover piece (the gap held at its own), or
// two of the library's turnouts and a straight between them (part 5: the
// gap held at the line's where it starts); the two tracks cut by it. The tracks are the axis's exact offset curves,
// kept as samples; "Split" fits each run with a chain of arcs within a
// millimetre (an alignment of its own).

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

#include <openrts/formats/route_world.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/model.hpp>
#include <openrts/track/network.hpp>

namespace openrts::track {

// A TrackBundle's fields as values (the component is not copied).
struct BundleFields {
    BundleAxis axis = BundleAxis::middle;
    std::vector<BundleTrack> tracks;
    std::vector<BundleSpacing> spacing;
    std::vector<BundleCrossover> crossovers;
    bool operator==(const BundleFields&) const = default;
};
[[nodiscard]] BundleFields bundle_fields(const TrackBundle& bundle);
void set_bundle_fields(TrackBundle& bundle, const BundleFields& fields);

// The axis in the route: its length, its pose at a chainage, and the
// chainages to sample at besides the grid (its elements' ends).
struct BundleAxisLine {
    double length = 0.0;
    std::function<TrackPose(double)> pose;
    std::vector<double> breaks;
};
// The object's alignment's or formula's; none: neither, or one with
// mistakes.
[[nodiscard]] std::optional<BundleAxisLine> bundle_axis(const scene::Object& object);

// A crossover's own geometry, from its piece: its two parallel lines (x in
// its space, the left one first), where they start (z), their length, and
// its connectors at their ends.
struct CrossoverGeometry {
    double left = 0.0, right = 0.0; // m
    double start = 0.0;             // m
    double length = 0.0;            // m
    // The left line's start and end, the right line's start and end.
    std::array<std::uint32_t, 4> connectors{};
    [[nodiscard]] double spacing() const noexcept { return right - left; }
};
// None: not a crossover (two parallel straight lines of the same length
// with a path from one to the other).
[[nodiscard]] std::optional<CrossoverGeometry> crossover_geometry(const TrackPieceDefinition& piece);

// A turnout's own geometry, for a crossover of two of them: its toe, its
// straight path (along the piece's forward line from the toe) and where
// its diverging path ends (how far along, how far aside, its angle there).
struct TurnoutGeometry {
    std::uint32_t toe = 0, straight = 0, diverging = 0; // its connectors
    glm::dvec3 toe_at{0.0}; // the toe's place in the piece
    double forward = 0.0;   // radians: the piece's heading from its toe in
    double length = 0.0;    // m: its straight path's
    double along = 0.0;     // m: the diverging end from the toe along it
    double side = 0.0;      // m: and aside (right positive: a right-hand turnout)
    double angle = 0.0;     // radians: the diverging end's heading off the forward one
};
// None: not a plain turnout (two paths from one toe, one straight, the
// other ending aside within 45 degrees).
[[nodiscard]] std::optional<TurnoutGeometry> turnout_geometry(const TrackPieceDefinition& piece);
// The length along the tracks of a crossover of two such turnouts between
// tracks `gap` m apart (the straight between them included); none: the
// gap too narrow for them.
[[nodiscard]] std::optional<double> turnout_crossover_length(const TurnoutGeometry& turnout, double gap);

// A track's pose at the axis's chainage `s`: `sigma` the length along the
// track from its run's start; in the route.
struct BundleSample {
    double s = 0.0;
    double sigma = 0.0;
    glm::dvec3 position{0.0};
    double heading = 0.0;   // radians, right positive
    double grade = 0.0;     // rise per metre
    double cant = 0.0;      // mm
    double curvature = 0.0; // 1/m, right positive
    [[nodiscard]] TrackPose pose() const { return {position, heading, grade, cant, curvature}; }
};

// One track between the line's ends and its crossovers.
struct BundleRun {
    std::uint32_t track = 0;     // from the left, 0-based
    double from = 0.0, to = 0.0; // along the axis
    std::vector<BundleSample> samples;
    // The crossover (BundleShape::crossovers()), its piece and that
    // piece's connector at the run's start and end; none: the line's end.
    std::optional<std::size_t> from_crossover, to_crossover;
    std::uint32_t from_piece = 0, to_piece = 0;
    std::uint32_t from_connector = 0, to_connector = 0;
    [[nodiscard]] double length() const noexcept { return samples.empty() ? 0.0 : samples.back().sigma; }
    // Its ends as connectors (the heading out of the run).
    [[nodiscard]] Connector start() const;
    [[nodiscard]] Connector end() const;
};

// A piece of a crossover where it lies (route).
struct BundleCrossoverPiece {
    std::shared_ptr<const TrackPieceDefinition> piece;
    glm::dvec3 position{0.0};
    glm::dquat rotation{1.0, 0.0, 0.0, 0.0};
};

// A track cut by a crossover: from and to along the axis, the crossover's
// piece there and its connectors where the cut starts and ends.
struct BundleCut {
    std::uint32_t track = 0;
    double from = 0.0, to = 0.0;
    std::uint32_t piece = 0;
    std::uint32_t from_connector = 0, to_connector = 0;
};

// A crossover laid in the line: a crossover piece, or two turnouts (the
// first at `from` on the track it leaves forward, the second turned round
// at `to` on the other) and the straight between their diverging ends.
struct BundleCrossoverPlace {
    std::size_t index = 0;       // in the component's list
    std::uint32_t left = 0;      // its tracks: left and left + 1 (0-based)
    double from = 0.0, to = 0.0; // along the axis
    double spacing = 0.0;        // m: the gap held in it
    std::vector<BundleCrossoverPiece> pieces;
    std::array<BundleCut, 2> cuts;
    std::optional<CrossoverGeometry> geometry; // a crossover piece's
    std::optional<TurnoutGeometry> turnout;    // two turnouts'
    // Two turnouts: the straight between them (BundleShape::links()); none
    // when their diverging ends meet.
    std::optional<std::size_t> link;
};

// What is wrong with a line. `message` English with "%s" for `arguments`
// in order (the interface translates the template, as FormulaError's).
struct BundleIssue {
    std::string message;
    std::vector<std::string> arguments;
    double at = 0.0;                      // chainage
    std::optional<std::uint32_t> track;   // 0-based
    std::optional<std::size_t> crossover; // in the component's list
};
[[nodiscard]] std::string bundle_issue_message(const BundleIssue& issue);

// The line's tracks' radius against the project's limits: the checks'
// (check.hpp).
inline constexpr double bundle_default_gap = 4.1;  // m
inline constexpr std::size_t bundle_max_tracks = 4;

class BundleShape {
public:
    BundleShape(const BundleAxisLine& axis, const BundleFields& bundle, const PieceSource& pieces);
    // Drawable: 2-4 tracks along an axis.
    [[nodiscard]] bool ok() const noexcept { return !runs_.empty(); }
    [[nodiscard]] std::size_t tracks() const noexcept { return tracks_; }
    [[nodiscard]] double length() const noexcept { return length_; }
    [[nodiscard]] const std::vector<BundleRun>& runs() const noexcept { return runs_; }
    [[nodiscard]] const std::vector<BundleCrossoverPlace>& crossovers() const noexcept { return crossovers_; }
    // The straights between two turnouts of a crossover, as runs from the
    // first's diverging end (piece 0) to the second's (piece 1).
    [[nodiscard]] const std::vector<BundleRun>& links() const noexcept { return links_; }
    [[nodiscard]] const std::vector<BundleIssue>& issues() const noexcept { return issues_; }
    // A track's offset from the axis at s (m, right positive) and the gap
    // between a track and the next (m).
    [[nodiscard]] double offset(std::uint32_t track, double s) const;
    [[nodiscard]] double gap(std::uint32_t left, double s) const;
    // Each track's sharpest radius (m; infinity: straight all along).
    [[nodiscard]] const std::vector<double>& sharpest() const noexcept { return sharpest_; }
    // The line's connectors: track n's start 2n, its end 2n + 1.
    [[nodiscard]] std::vector<Connector> connectors() const;
    // The pose of a track at the axis's s (the run's sigma left 0).
    [[nodiscard]] BundleSample sample(std::uint32_t track, double s) const;

private:
    struct Segment {
        double from = 0.0, to = 0.0;
        double a = 0.0, b = 0.0; // the gap at its ends
        bool change = false;
        SpacingChange kind = SpacingChange::arcs;
    };
    struct Hold {
        std::uint32_t gap = 0;
        double from = 0.0, to = 0.0, value = 0.0;
    };
    struct Value {
        double value = 0.0, slope = 0.0, bend = 0.0;
    };
    BundleAxisLine axis_;
    std::size_t tracks_ = 0;
    double length_ = 0.0;
    BundleAxis axis_kind_ = BundleAxis::middle;
    std::vector<std::optional<float>> cants_;
    std::array<std::vector<Segment>, 3> gaps_;
    std::vector<Hold> holds_;
    std::vector<BundleRun> runs_;
    std::vector<BundleRun> links_;
    std::vector<BundleCrossoverPlace> crossovers_;
    std::vector<BundleIssue> issues_;
    std::vector<double> sharpest_;

    [[nodiscard]] Value gap_value(std::uint32_t gap, double s, bool held = true) const;
    [[nodiscard]] Value offset_value(std::uint32_t track, double s) const;
    [[nodiscard]] BundleSample sample_at(std::uint32_t track, double s, const TrackPose& axis) const;
};

// The object's line (its TrackBundle beside its alignment or formula),
// made once for the same fields (a cache, thread-safe); nullptr: no line,
// or its axis has mistakes.
[[nodiscard]] std::shared_ptr<const BundleShape> bundle_shape(const scene::Object& object, const PieceSource& pieces);

// A run's centre line for the game, its samples from `origin` (as
// sampled_curve; the distance along it the run's).
[[nodiscard]] formats::TrackCurve bundle_curve(const BundleRun& run, const glm::dvec3& origin);

// A run fitted as an alignment of its own: a chain of arcs through its
// samples, each within half a millimetre of them and its heading within
// 0.006 degrees at its end, as intersection points with radii (no
// transitions); its profile straight grades within a millimetre; each
// arc's cant the run's at its middle. In the space of `origin` (its first
// sample's place, not turned).
struct FittedAlignment {
    glm::dvec3 origin{0.0};
    std::vector<AlignmentPoint> points;
    std::vector<ProfilePoint> profile;
    double deviation = 0.0; // m: the samples' farthest from it
    double kink = 0.0;      // radians: its end's heading off the last sample's
    std::size_t breaks = 0; // the places no arc follows the samples (they turn at a point)
};
// `join`: how far, in metres, the line may leave the samples where they
// turn at a point (a kink between two laid tracks): the turn is spread over
// as many metres as that allows. 0: made within one step of the samples.
[[nodiscard]] FittedAlignment fit_alignment(std::span<const BundleSample> samples, double join = 0.0);

} // namespace openrts::track
