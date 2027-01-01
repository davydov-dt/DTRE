// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <openrts/formats/object_index.hpp>
#include <openrts/simulation/track_geometry.hpp>

// Track retarders (вагонные замедлители, the hump's brakes): RTS's
// `.objectindex` retarders on the track (docs/reverse/track.md, "Track
// retarders"; docs/track.md). Each point brakes the cars near it with its
// force: min + (max - min) x setting / 100, the setting (0..100 %) the
// dispatcher's. A car whose centre is within MaxEffRadius of the point,
// along the track, gets all of it; beyond, EffDecline N less per metre. The
// force joins the car's brake force as friction: it slows the car to a stop
// either way and never pushes it.
//
// openRTS differs from RTS in two places, both general: the distance runs
// along the track through junctions whichever way they are set (RTS: the
// same TDB node only, so a point near a node's end missed a car past it),
// from the car's centre (RTS: a quarter of the car's length off it); the
// point goes on the nearest track (RTS: the first 5 m sample within 5.1 m).
namespace openrts::simulation {

class TrackNetwork;

class Retarders {
public:
    struct Point {
        std::uint32_t retarder{}; // the ref's ID
        std::uint32_t index{};    // in its Points
        TrackPoint at;            // where it stands
        // On the track: its node and offset; none, it brakes nothing.
        bool placed = false;
        std::uint32_t node{};
        double offset{};
        float radius{}, decline{};
        float setting{}; // %, 0..100
        float force{};   // N at the setting
        float reach{};   // m along the track where the force runs out
    };
    struct Retarder {
        std::uint32_t id{};
        std::string name;
        std::string shape;
        std::string sound;
        formats::RoutePosition position;
        float min_force{}, max_force{}; // N
        std::size_t first{}, count{};   // its points in points()
    };

    // The route's retarders put on `network`'s track (a point with no track
    // within 5.1 m is not placed).
    [[nodiscard]] static std::unique_ptr<Retarders> build(const formats::RouteRetarders& route, const TrackNetwork& network);
    // Points that found no track.
    [[nodiscard]] std::size_t unplaced() const noexcept;

    [[nodiscard]] const std::vector<Retarder>& retarders() const noexcept { return retarders_; }
    [[nodiscard]] const std::vector<Point>& points() const noexcept { return points_; }
    [[nodiscard]] const Retarder* retarder(std::uint32_t id) const noexcept;
    [[nodiscard]] const Point* point(std::uint32_t retarder, std::uint32_t index) const noexcept;
    [[nodiscard]] bool empty() const noexcept { return points_.empty(); }

    // Sets a point's setting (%, held to 0..100); false: no such point.
    bool set(std::uint32_t retarder, std::uint32_t index, float setting);
    // Every point back at its InitialState.
    void reset();
    // The point's setting from the file (InitialState).
    [[nodiscard]] float initial(std::uint32_t retarder, std::uint32_t index) const noexcept;
    // Counts each change of a setting.
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }
    // Whether any point brakes at its setting.
    [[nodiscard]] bool active() const noexcept { return active_ > 0; }

    // The force on a car whose centre stands at `offset` along vector node
    // `node`, N: every point reaching it.
    [[nodiscard]] float force_at(std::uint32_t node, double offset) const;
    // A point's force at `distance` m along the track from it.
    [[nodiscard]] static float force_at_distance(const Point& point, double distance) noexcept;
    // The distance along the track from point `point` (in points()) to
    // `offset` on `node`, through any junctions, if within its reach.
    [[nodiscard]] std::optional<double> distance(std::size_t point, std::uint32_t node, double offset) const;

private:
    // Where a point reaches on a node: the distance there is the least of
    // |offset - own| (its own node), start + offset (reached at the node's
    // start), end + (length - offset) (at its end).
    struct Reach {
        std::size_t point{};
        double own = -1.0; // the point's offset on its own node, -1 another node
        double start = -1.0, end = -1.0; // -1: not reached that way
        double length{};
    };
    void reach_from(std::size_t point, const TrackNetwork& network);
    void update_force(Point& point);

    std::vector<Retarder> retarders_;
    std::vector<Point> points_;
    std::vector<float> initial_;
    std::unordered_map<std::uint32_t, std::vector<Reach>> reach_; // by node
    std::uint64_t revision_ = 0;
    std::size_t active_ = 0; // points with a force above 0
};

// The route's `.objectindex` retarders put on `network` (formats::
// load_route_retarders, Retarders::build); none: nothing set. What came of
// it, for the log.
struct RetarderLoad {
    std::size_t retarders{}, points{}, unplaced{};
    std::string error; // a file that did not read
};
RetarderLoad load_retarders(const core::Vfs& vfs, const core::VirtualPath& route, TrackNetwork& network);

} // namespace openrts::simulation
