// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A way along the scene's rails from one place to another (the contact
// line's tool, docs/editor.md): through the track objects' paths as they
// meet end to end, the shortest one that never turns back. The scene's
// alone: no track database is built for it (a train path's way is
// project/train_paths.hpp's). And the tracks near a place, for what stands
// beside them.

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/track/attach.hpp>
#include <openrts/track/model.hpp>

namespace openrts::track {

// A stretch of one path of a track object: from `from` to `to` along it
// (`to` less: against it), `start` m along the way.
struct TrackWayLeg {
    scene::ObjectId track = 0;
    std::uint32_t path = 0;
    double from = 0.0, to = 0.0;
    double start = 0.0;
    TrackPathLine line;
    [[nodiscard]] double length() const noexcept { return from < to ? to - from : from - to; }
    [[nodiscard]] bool reversed() const noexcept { return to < from; }
};

struct TrackWay {
    std::vector<TrackWayLeg> legs;
    double length = 0.0;
    [[nodiscard]] bool empty() const noexcept { return legs.empty(); }
    [[nodiscard]] const TrackWayLeg& leg(double s) const;
    // The track at `s` m along it (clamped), its heading the way it goes,
    // its grade and curvature for that way.
    [[nodiscard]] TrackPose pose(double s) const;
    [[nodiscard]] TrackSpot spot(double s) const;
    [[nodiscard]] TrackPlaceFound place(double s) const;
    // Where a place of the track is along it (none: not on it).
    [[nodiscard]] std::optional<double> at(const TrackSpot& spot) const;
};

class TrackWays {
public:
    explicit TrackWays(TrackPathIndex index);

    [[nodiscard]] const TrackPathIndex& index() const noexcept { return index_; }
    // None: no way, or one longer than `longest` m.
    [[nodiscard]] std::optional<TrackWay> find(const TrackSpot& from, const TrackSpot& to, double longest = 60000.0) const;
    // From a place on along the track, `metres` at most, the straighter way
    // at a switch: `against` its path's way or along it.
    [[nodiscard]] TrackWay on_from(const TrackSpot& from, bool against, double metres) const;

    // A track beside a place: how far, square to `pose` (+ right), its
    // nearest point.
    struct Beside {
        std::size_t entry = 0; // of index()
        double aside = 0.0;
        glm::dvec3 position{0.0};
    };
    // The tracks (one place each, its nearest) within `reach` m of a pose in
    // plan and 3 m in height, the one the pose is on among them.
    [[nodiscard]] std::vector<Beside> beside(const TrackPose& pose, double reach) const;

private:
    struct End {
        std::size_t entry = 0;
        bool last = false; // its path's end, not its start
    };
    struct Segment {
        std::size_t entry = 0;
        glm::dvec3 a{0.0}, b{0.0};
    };
    TrackPathIndex index_;
    std::unordered_map<scene::ObjectId, std::vector<std::size_t>> of_;
    std::vector<std::vector<End>> joined_; // by entry * 2 + last: the ends it runs on into
    std::vector<Segment> segments_;
    std::unordered_map<long long, std::vector<std::uint32_t>> cells_;

    [[nodiscard]] std::optional<std::size_t> entry_of(const TrackSpot& spot) const;
};

} // namespace openrts::track
