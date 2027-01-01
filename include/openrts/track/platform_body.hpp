// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The platforms people stand on (docs/editor.md, "Platforms"): a
// TrackPlatformBody beside the TrackPlatform of an object on the track. All
// of it is worked out from the track there - it runs along the object's
// stretch, over the joints and through the switches as the trains do -, so
// it follows the track by itself, in the editor and in the built route
// alike: the placer (placements.hpp) hands it on in pieces as
// formats::StructureShape, its lamps, benches and bins as models of the
// author's.
//
// - Its edge stands off the track by the structure clearance (GOST 9238 for
//   the 1520 mm gauge; the same numbers in the TSI INF, 4.2.9.3): 1.745 m
//   from the axis for a platform 200 mm over the rail heads, 1.920 m for a
//   higher one, and 36/R m more on a curve, on both its sides; measured in
//   the plane of the tilted rails.
// - An island takes its far edge from the track beside, so its width is the
//   tracks'.
// - Its ends: a ramp, stairs, or a wall.
//
// Lengths in metres, headings as geometry.hpp's. "Along" is from the
// object's place the way it faces, "back" from the edge away from the track.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <openrts/formats/route_world.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/geometry.hpp>

namespace openrts::track {

struct PlatformThing;
struct TrackPlatformBody;
void describe(reflect::Type<PlatformThing>& type);
void describe(reflect::Type<TrackPlatformBody>& type);

inline constexpr double platform_width_least = 1.5, platform_width_most = 30.0;
inline constexpr double platform_height_least = 0.0, platform_height_most = 1.4;
// The low, the middle and the high platform, over the rail heads.
inline constexpr double platform_low = 0.2, platform_middle = 0.55, platform_high = 1.1;
// The ground at a platform lies this far under the rail heads: a track's.
inline constexpr double platform_ground = 0.375;
// A track beside is an island's other one when its axis is no farther.
inline constexpr double platform_island_reach = 34.0;

enum class PlatformSide : std::uint8_t { right, left };
enum class PlatformSurface : std::uint8_t { asphalt, paving, slabs };
// Under its edge: a wall, or posts with nothing between.
enum class PlatformWall : std::uint8_t { solid, posts };
enum class PlatformEnd : std::uint8_t { ramp, stairs, wall };

// Models along it: lamps, benches, bins.
struct PlatformThing {
    reflect::AssetPath model;
    double step = 30.0;  // m between two
    double first = 15.0; // m from the platform's first end
    double back = 0.0;   // m from the edge; 0: at the back (an island: its middle)
    double turn = 0.0;   // degrees: 0, its +Z to the track
    bool operator==(const PlatformThing& other) const;
};

struct PlatformFields {
    PlatformSide side = PlatformSide::right; // of the way the object faces
    double height = platform_high;           // over the rail heads
    double width = 4.0;
    PlatformSurface surface = PlatformSurface::asphalt;
    bool island = false; // to the track beside
    PlatformWall wall = PlatformWall::solid;
    PlatformEnd start = PlatformEnd::ramp, end = PlatformEnd::ramp;
    bool railing = true;   // at the back and round the ends
    bool warning = true;   // the yellow line and the tactile strip
    double edge = 0.0;     // m from the track's axis; 0: by the clearance
    reflect::AssetPath material; // its top's own (a .material.json5)
    double material_size = 4.0;  // m its picture covers
    std::vector<PlatformThing> things;
    bool operator==(const PlatformFields& other) const;
};

struct TrackPlatformBody final : scene::ComponentOf<TrackPlatformBody>, PlatformFields {
    TrackPlatformBody& operator=(const PlatformFields& fields) {
        PlatformFields::operator=(fields);
        return *this;
    }
};

[[nodiscard]] bool is_platform_body(const scene::Object& object) noexcept;

// The track's poses the way the trains go from a spot (`reversed`: against
// its path), each `step` metres, `count` steps at most; fewer where it ends.
[[nodiscard]] std::vector<TrackPose> track_poses(const scene::Scene& scene, const PieceSource& pieces, const TrackSpot& from, bool reversed, std::size_t count,
                                                 double step);

// How far from the track's axis an edge that high stands on the straight,
// and how much more where the track curves so (1/m).
[[nodiscard]] double platform_clearance(double height) noexcept;
[[nodiscard]] double platform_widening(double curvature) noexcept;

// The track beside platforms, looked at once for a scene.
class PlatformScene {
public:
    PlatformScene(const scene::Scene& scene, const PieceSource& pieces);
    ~PlatformScene();
    PlatformScene(const PlatformScene&) = delete;
    PlatformScene& operator=(const PlatformScene&) = delete;
    [[nodiscard]] const TrackPathIndex& tracks() const; // made when first asked for

    struct Impl;
    [[nodiscard]] const Impl& impl() const noexcept { return *impl_; }

private:
    std::unique_ptr<Impl> impl_;
};

// Where a platform is: its edge along the track, its width there.
struct PlatformPlace {
    glm::dvec3 edge{0.0}; // the edge's top, the route's metres
    glm::dvec2 back{0.0}; // the unit vector from the track, in plan
    double heading = 0.0; // the way it runs
    double width = 0.0;
    double far_height = 0.0; // the top's at the other side
    double crown = 0.0;      // an island's: rise per metre from both its edges
    double ground = 0.0;     // where the ground is to be
    [[nodiscard]] double top(double from_edge) const noexcept;
};

class PlatformLine {
public:
    PlatformLine() = default;
    // Along an object's stretch: its TrackAttachment and TrackPlatform.
    PlatformLine(const scene::Object& object, const PlatformScene& scene);

    [[nodiscard]] bool ok() const noexcept { return length_ > 0.0; }
    [[nodiscard]] double length() const noexcept { return length_; }
    // Past its ends the track's way goes on: a ramp's.
    [[nodiscard]] PlatformPlace at(double along) const;
    [[nodiscard]] TrackPose track(double along) const;
    [[nodiscard]] glm::dvec3 point(double along, double back) const; // on its top
    [[nodiscard]] double narrowest() const noexcept { return narrowest_; }
    // An island with no track beside anywhere: `width` is what it has.
    [[nodiscard]] bool alone() const noexcept { return alone_; }
    // The track's objects and paths it goes along, in order.
    struct Under {
        scene::ObjectId track = 0;
        std::uint32_t path = 0;
        double from = 0.0, to = 0.0; // along the platform
    };
    [[nodiscard]] const std::vector<Under>& under() const noexcept { return under_; }
    // All of it as one number: another when the track there is another.
    [[nodiscard]] std::uint64_t key() const noexcept { return key_; }

private:
    double length_ = 0.0, first_ = 0.0, step_ = 1.0, narrowest_ = 0.0;
    bool alone_ = false;
    std::vector<TrackPose> poses_; // each `step_` from `first_`
    std::vector<PlatformPlace> places_;
    std::vector<Under> under_;
    std::uint64_t key_ = 0;
};

struct PlatformThingPlace {
    std::size_t thing = 0; // in the platform's list
    glm::dvec3 position{0.0};
    double heading = 0.0;
};
[[nodiscard]] std::vector<PlatformThingPlace> platform_things(const PlatformFields& platform, const PlatformLine& line);
[[nodiscard]] std::size_t platform_piece_count(double length) noexcept;
[[nodiscard]] glm::dvec3 platform_piece_origin(const PlatformLine& line, std::size_t piece); // its middle

class PlatformShape {
public:
    PlatformShape(const PlatformFields& platform, std::shared_ptr<const PlatformLine> line);
    ~PlatformShape();
    PlatformShape(PlatformShape&&) noexcept;
    PlatformShape& operator=(PlatformShape&&) noexcept;

    [[nodiscard]] const PlatformLine& line() const noexcept;
    [[nodiscard]] std::size_t pieces() const noexcept;
    [[nodiscard]] glm::dvec3 piece_origin(std::size_t piece) const;
    [[nodiscard]] formats::StructureShape piece(std::size_t piece) const;
    // Where it begins and ends with its ramps and stairs.
    [[nodiscard]] double first() const noexcept;
    [[nodiscard]] double last() const noexcept;
    // Its surface there (a ramp's, a stair's slope too); none beside it.
    [[nodiscard]] std::optional<double> surface(double along, double back) const;
    // The same at a place of the route.
    [[nodiscard]] std::optional<double> surface_at(const glm::dvec2& place) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

void register_platform_components(scene::Registry& registry);

} // namespace openrts::track
