#pragma once

// A point of the world tied to the track it lies by: the places on the
// route's track within a reach of it sideways, the way a car's own test sees
// it (a pickup's point within so far of a car's axis, cargo_view.cpp), one
// per stretch of track, and the track either way of such a place. The
// bounds and loading zones (Ctrl+Num*, object_bounds.hpp) draw where each
// pickup point lands on the track with it; kept apart for whatever else
// ties points to the track later (track retarders).

#include <cstdint>
#include <vector>

#include <openrts/simulation/track_network.hpp>

namespace openrts::viewer {

struct TrackAttachment {
    std::uint32_t node{};        // the vector node
    double offset{};             // along it, m
    double distance{};           // from the point to the track there, m, in the horizontal plane
    simulation::TrackPoint foot; // the track's point there
};

// m between two points in the horizontal plane (their tiles counted).
[[nodiscard]] double horizontal_distance(const simulation::TrackPoint& a, const simulation::TrackPoint& b);

// Every vector node passing within `reach` m of `at` in the horizontal
// plane (the height is not asked: a car's test is across its axis only), at
// its nearest point: sampled every metre, then refined; nearest first. A
// node whose nearest point is one of its ends leaves the point to the track
// beyond that end (the same rails go on there) unless the track ends there.
[[nodiscard]] std::vector<TrackAttachment> track_attachments(const simulation::TrackNetwork& network,
                                                             const simulation::TrackPoint& at, double reach);

// The track either way of an attachment: from `behind` m back to `ahead` m
// on, a point every `step` m, through the junctions as they are set now
// (nothing is thrown); an end of track ends it. The attachment's own point
// is among them, at `centre`.
struct TrackStretch {
    std::vector<simulation::TrackPoint> points;
    std::size_t centre{};
};
[[nodiscard]] TrackStretch track_stretch(simulation::TrackNetwork& network, const TrackAttachment& at, double behind,
                                         double ahead, double step = 2.0);

} // namespace openrts::viewer
