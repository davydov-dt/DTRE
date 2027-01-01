// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/track_attach.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

#include <openrts/simulation/track_traveller.hpp>

namespace openrts::simulation {

double horizontal_distance(const TrackPoint& a, const TrackPoint& b) {
    const double dx = static_cast<double>(a.tile_x - b.tile_x) * tile_size + (a.x - b.x);
    const double dz = static_cast<double>(a.tile_z - b.tile_z) * tile_size + (a.z - b.z);
    return std::hypot(dx, dz);
}

std::vector<TrackAttachment> track_attachments(const TrackNetwork& network, const TrackPoint& at,
                                               const double reach) {
    struct Candidate {
        TrackAttachment place;
        bool at_joint = false; // nearest at an end where the track goes on
    };
    std::vector<Candidate> found;
    constexpr double step = 1.0;
    constexpr double gaps = 5.0; // m
    for (std::uint32_t i = 1; i < network.node_count(); ++i) {
        const auto* node = network.node(i);
        if (!node || node->kind != formats::TrackNodeKind::vector || node->sections.empty() || node->length <= 0.0) continue;
        // A node whose start is farther than its length (and the reach) cannot come near.
        const auto start = network.point(i, 0.0);
        if (!start || horizontal_distance(*start, at) > node->length + reach + step) continue;
        double best = (std::numeric_limits<double>::max)();
        double best_offset = 0.0;
        double stride = step;
        for (double offset = 0.0;; offset += stride) {
            const double o = (std::min)(offset, node->length);
            stride = step;
            if (const auto p = network.point(i, o)) {
                const double d = horizontal_distance(*p, at);
                if (d < best) {
                    best = d;
                    best_offset = o;
                }
                // Along the track the distance changes by no more than the
                // way gone, so far from the point the samples are far apart
                // (`gaps`: the route's sections may not quite meet).
                stride = (std::max)(step, (d - reach - gaps) * 0.95);
            }
            if (o >= node->length) break;
        }
        if (best > reach + step) continue;
        // Refined round the best sample (as TrackNetwork::locate does).
        for (double span = step; span > 0.005; span *= 0.5) {
            const double centre = best_offset;
            for (const double candidate : {centre - span * 0.5, centre + span * 0.5}) {
                if (candidate < 0.0 || candidate > node->length) continue;
                if (const auto p = network.point(i, candidate)) {
                    const double d = horizontal_distance(*p, at);
                    if (d < best) {
                        best = d;
                        best_offset = candidate;
                    }
                }
            }
        }
        if (best > reach) continue;
        const auto foot = network.point(i, best_offset);
        if (!foot) continue;
        Candidate c{.place = {.node = i, .offset = best_offset, .distance = best, .foot = *foot}};
        const bool at_start = best_offset <= 0.01;
        const bool at_end = best_offset >= node->length - 0.01;
        if (at_start || at_end) {
            const std::size_t pin = at_start ? 0 : 1;
            const auto* beyond = pin < node->pins.size() ? network.node(node->pins[pin].node) : nullptr;
            c.at_joint = beyond && beyond->kind != formats::TrackNodeKind::end;
        }
        found.push_back(std::move(c));
    }
    // A node's end where the rails go on: the node beyond has the point (its
    // own nearest place, nearer), unless none does (the point right at a
    // junction: the nearest of those ends stays).
    std::vector<TrackAttachment> out;
    for (std::size_t i = 0; i < found.size(); ++i) {
        const auto& c = found[i];
        if (c.at_joint) {
            bool covered = false;
            for (std::size_t j = 0; j < found.size() && !covered; ++j) {
                if (j == i) continue;
                const auto& o = found[j];
                const bool nearer = o.place.distance < c.place.distance - 1e-6 || (std::abs(o.place.distance - c.place.distance) <= 1e-6 && j < i);
                covered = nearer && horizontal_distance(o.place.foot, c.place.foot) <= reach + step;
            }
            if (covered) continue;
        }
        out.push_back(c.place);
    }
    std::sort(out.begin(), out.end(), [](const TrackAttachment& a, const TrackAttachment& b) { return a.distance < b.distance; });
    return out;
}

TrackStretch track_stretch(TrackNetwork& network, const TrackAttachment& at, const double behind, const double ahead,
                           const double step) {
    const auto walk = [&](const bool forward, const double length, std::vector<TrackPoint>& out) {
        if (length <= 0.0 || step <= 0.0) return;
        TrackTraveller traveller(network, at.node, at.offset, forward);
        double done = 0.0;
        while (done < length - 1e-6) {
            // JunctionMode::plain: the selected branches followed, nothing changed.
            const auto moved = traveller.move((std::min)(step, length - done));
            if (moved.moved <= 1e-6) break;
            out.push_back(traveller.pose());
            done += moved.moved;
            if (!moved.ok()) break;
        }
    };
    std::vector<TrackPoint> back, front;
    walk(false, behind, back);
    walk(true, ahead, front);
    TrackStretch stretch;
    stretch.points.assign(back.rbegin(), back.rend());
    stretch.centre = stretch.points.size();
    stretch.points.push_back(at.foot);
    stretch.points.insert(stretch.points.end(), front.begin(), front.end());
    return stretch;
}

} // namespace openrts::simulation
