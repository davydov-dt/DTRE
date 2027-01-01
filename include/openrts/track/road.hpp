// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Roads in the track scene (docs/editor.md, "Roads"): one road is one
// object, its points from its Transform. Everything else is worked out from
// them here, the same for the editor's live tiles and the built route: the
// placer (placements.hpp) hands the road on in pieces as
// formats::StructureShape, no file is made.
//
// - RoadPoint: a corner of the road's line, rounded by an arc that takes as
//   much room as there is (or by a radius of its own).
// - `levels`: the road's heights along it, laid on the ground by the editor
//   (road_levels: smoothed, held to a steepest grade, brought to the rail
//   heads at a crossing), for the game has no ground when it places it.
// - RoadCrossing: a track it crosses on the level: between the rails and
//   beside them a deck with grooves for the flanges, in the rail heads'
//   plane (its cant and grade).
// - RoadJoin: another road it ends at (its mouth widened by arcs to that
//   road's edge) or goes over (a mouth on each side, that road flat there).
//   The road that has the join is the lesser one; the other knows nothing
//   of it, the placer tells it where its edge lines stop.
//
// Lengths in metres, headings as geometry.hpp's. "Aside" is to the right of
// the way the road runs.

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <openrts/formats/route_world.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/geometry.hpp>

namespace openrts::track {

struct RoadPoint;
struct RoadCrossing;
struct RoadJoin;
struct TrackRoad;
void describe(reflect::Type<RoadPoint>& type);
void describe(reflect::Type<RoadCrossing>& type);
void describe(reflect::Type<RoadJoin>& type);
void describe(reflect::Type<TrackRoad>& type);

inline constexpr double road_width_least = 2.5, road_width_most = 30.0;
inline constexpr double road_shoulder_most = 5.0;
// Between two of `levels`, at most.
inline constexpr double road_level_step = 5.0;
// A road this far under or over a track's rail heads does not cross it on
// the level: a bridge, a tunnel.
inline constexpr double road_bridge_height = 3.0;
// A deck reaches this far from the track's axis.
inline constexpr double road_deck_reach = 2.0;
// The least angle between a road and a track (or another road) it is made
// to cross, degrees.
inline constexpr double road_crossing_angle = 30.0, road_join_angle = 20.0;
// An end this far past the other road's edge, m, is an end at it.
inline constexpr double road_join_past = 8.0;

enum class RoadSurface : std::uint8_t { asphalt, slabs, gravel, dirt };
// White lines: none, the middle one, the edges' too.
enum class RoadMarking : std::uint8_t { none, centre, full };

struct RoadPoint {
    glm::dvec3 place{0.0}; // from the object's Transform; y: the height with no `levels`
    double radius = 0.0;   // 0: as much as there is room for
    bool operator==(const RoadPoint&) const = default;
};

struct RoadCrossing {
    reflect::ObjectRef track;
    std::uint32_t path = 0;
    double distance = 0.0;   // along the path
    double at = 0.0;         // along the road
    glm::dvec3 place{0.0};   // the middle of the rail heads, from the Transform
    double heading = 0.0;    // degrees: the way the path runs
    double grade = 0.0;      // rise per metre along it
    double tilt = 0.0;       // rise per metre to its right (the cant)
    double curvature = 0.0;  // 1/m, + to the right
    bool operator==(const RoadCrossing&) const = default;
};

enum class RoadJoinKind : std::uint8_t { start, end, across };
struct RoadJoin {
    reflect::ObjectRef road;
    RoadJoinKind kind = RoadJoinKind::end;
    double at = 0.0;      // along this road: on the other's axis
    double road_at = 0.0; // along the other
    bool operator==(const RoadJoin&) const = default;
};

// A road's fields: those a person sets, its points, and what is worked out
// when it is laid (levels, crossings, joins).
struct RoadFields {
    RoadSurface surface = RoadSurface::asphalt;
    double width = 6.0;    // the carriageway
    RoadMarking marking = RoadMarking::centre;
    double shoulder = 1.0; // each side; 0: none
    reflect::AssetPath material; // the carriageway's own (a .material.json5); none: the surface's
    double material_size = 4.0;  // m its picture covers
    double smooth = 60.0;        // the ground's waves shorter than this are smoothed out
    double steepest = 80.0;      // per mille
    double join_radius = 8.0;    // a mouth's arcs
    std::vector<RoadPoint> points;
    std::vector<double> levels;  // from the Transform, evenly from the start to the end
    std::vector<RoadCrossing> crossings;
    std::vector<RoadJoin> joins;
    bool operator==(const RoadFields& other) const;
};

struct TrackRoad final : scene::ComponentOf<TrackRoad>, RoadFields {
    TrackRoad& operator=(const RoadFields& fields) {
        RoadFields::operator=(fields);
        return *this;
    }
};

[[nodiscard]] bool is_road_object(const scene::Object& object) noexcept;

// ---- The line -------------------------------------------------------------

struct RoadPose {
    glm::dvec3 position{0.0};
    double heading = 0.0;
    double curvature = 0.0;
    double grade = 0.0; // rise per metre
};

// A road's axis, from its Transform (or, `moved`, in the route's metres).
class RoadLine {
public:
    RoadLine() = default;
    explicit RoadLine(const RoadFields& road);
    // The same moved from one Transform's space into another's (another road
    // seen from this one's).
    [[nodiscard]] RoadLine moved(const scene::Transform& from, const scene::Transform& to) const;

    [[nodiscard]] bool ok() const noexcept { return length_ > 0.0; }
    [[nodiscard]] double length() const noexcept { return length_; }
    // Past an end it goes on straight and level with the end's grade.
    [[nodiscard]] RoadPose at(double s) const;
    [[nodiscard]] PlanPose plan(double s) const;
    [[nodiscard]] double height(double s) const;
    // The nearest place of the axis to a point in plan (not past the ends).
    struct Foot {
        double at = 0.0;
        double aside = 0.0;    // + right
        double distance = std::numeric_limits<double>::infinity();
    };
    [[nodiscard]] Foot nearest(const glm::dvec2& point) const;
    // By the road's points: where along the road each is passed (a corner:
    // the middle of its arc) and the arc's radius (0: none).
    struct Corner {
        double at = 0.0;
        double radius = 0.0;
    };
    [[nodiscard]] const std::vector<Corner>& corners() const noexcept { return corners_; }
    [[nodiscard]] double sharpest() const noexcept; // the least radius (infinite: straight)

private:
    struct Part {
        PlanPose start;
        Element element;
        double from = 0.0;
    };
    std::vector<Part> parts_;
    std::vector<Corner> corners_;
    std::vector<double> levels_; // evenly along it
    double length_ = 0.0;
};

// ---- Laying it on the ground (the editor's) --------------------------------

// The road's height wanted at a place: a crossing's rail heads, another
// road's surface.
struct RoadHold {
    double at = 0.0;
    double height = 0.0;
    double grade = 0.0; // the slope the road has there
};
// The heights evenly along the road from the ground's there (`ground`,
// the same many): its waves shorter than `smooth` out, no steeper than
// `steepest` (rise per metre), through the holds.
[[nodiscard]] std::vector<double> road_levels(double length, std::span<const double> ground, std::span<const RoadHold> holds, double smooth, double steepest);
// How many `levels` a road that long has.
[[nodiscard]] std::size_t road_level_count(double length);

// The tracks the road crosses, in order along it (two places nearer than
// half a metre: one). `ground`: the ground's height at a place (x, z),
// nothing where there is none; a track over or under it by more than
// road_bridge_height is a bridge's or a tunnel's.
using RoadGround = std::function<std::optional<double>(const glm::dvec2& place)>;
[[nodiscard]] std::vector<RoadCrossing> find_road_crossings(const RoadLine& route_line, const TrackPathIndex& tracks, const RoadGround& ground);
// The other roads it ends at or goes over: `others` in the same space.
struct OtherRoad {
    scene::ObjectId id = 0;
    const RoadLine* line = nullptr;
    double width = 0.0;
    bool through = true; // where the two cross it goes on whole and this road joins it
};
[[nodiscard]] std::vector<RoadJoin> find_road_joins(const RoadLine& line, double width, std::span<const OtherRoad> others);
// From where to where along its line there is a road: what of an end goes past
// the road it joins is left out.
[[nodiscard]] std::pair<double, double> road_extent(const RoadFields& road, double length) noexcept;
// How deep under the road's axis the ground is to lie, m.
inline constexpr double road_bed_margin = 0.06; // under its lowest edge
[[nodiscard]] double road_bed_depth(const RoadFields& road) noexcept;

// ---- The mesh ---------------------------------------------------------------

// What a road's mesh is made of besides the road itself, all in its space.
struct RoadNeighbour {
    RoadJoin join;
    RoadLine line; // the other road's
    double width = 0.0, shoulder = 0.0;
    double crown = 0.0; // the slope of its surface each side of its axis there
};
// Another road's mouth on this one: its edge line stops from..to on that
// side (0: both, and the middle line; the surface flat there).
struct RoadMouth {
    double from = 0.0, to = 0.0;
    int side = 0; // +1 right, -1 left
    bool operator==(const RoadMouth&) const = default;
};
struct RoadSetting {
    std::vector<RoadNeighbour> neighbours; // by the road's `joins`; those with no road left out
    std::vector<RoadMouth> mouths;
};

// The slope of a surface each side of its axis (rise per metre outwards is
// less than 0; here as a positive fall).
[[nodiscard]] double road_crown(RoadSurface surface) noexcept;

class RoadShape {
public:
    RoadShape(const RoadFields& road, RoadLine line, RoadSetting setting);
    ~RoadShape();
    RoadShape(RoadShape&&) noexcept;
    RoadShape& operator=(RoadShape&&) noexcept;

    [[nodiscard]] const RoadLine& line() const noexcept;
    // The road in pieces of some 100 m, each a model of its own.
    [[nodiscard]] std::size_t pieces() const noexcept;
    [[nodiscard]] glm::dvec3 piece_origin(std::size_t piece) const; // on the axis
    [[nodiscard]] formats::StructureShape piece(std::size_t piece) const;
    // The surface's height at a place of the road (`aside` within the
    // carriageway and the shoulders; on a deck the deck's).
    [[nodiscard]] double surface(double at, double aside) const;
    // The crossings it has decks at, by their number in the road's list
    // (the others are too sharp, or too near another).
    [[nodiscard]] std::vector<std::size_t> decks() const;
    // Where this road's mouths are on the roads it joins (in the order of
    // the setting's neighbours): what those need as RoadMouth.
    [[nodiscard]] std::vector<RoadMouth> mouths_on_neighbours() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
[[nodiscard]] std::size_t road_piece_count(double length) noexcept;

// What a road's shape needs of the scene (its neighbours and the mouths on
// it); `lines` its axes made once, by object.
class RoadScene {
public:
    explicit RoadScene(const scene::Scene& scene);
    ~RoadScene();
    RoadScene(const RoadScene&) = delete;
    RoadScene& operator=(const RoadScene&) = delete;
    [[nodiscard]] const RoadLine* line(scene::ObjectId road) const; // from its Transform
    [[nodiscard]] RoadSetting setting(const scene::Object& road) const;
    // Everything a road's mesh is made of, as text: another when the mesh
    // may be another.
    [[nodiscard]] std::uint64_t key(const scene::Object& road) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

void register_road_components(scene::Registry& registry);

} // namespace openrts::track
