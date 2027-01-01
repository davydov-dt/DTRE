// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A real route's speeds and grades for the interlocking's graph (include/openrts/signalling/route_profile.hpp).

#include <openrts/signalling/route_profile.hpp>

#include <openrts/simulation/speed_limits.hpp>
#include <openrts/simulation/track_network.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>

namespace openrts::signalling {

namespace {

constexpr std::int32_t steepest_ppm = 40000;

// A main track by its number: Roman («I», «II», «IА»).
bool main_track(const std::string& number) {
    return !number.empty() && (number[0] == 'I' || number[0] == 'V' || number[0] == 'X');
}

} // namespace

LineProfile route_profile(const simulation::TrackNetwork& network, const RouteLine& line, const float route_limit, RouteProfileReport* report) {
    const auto began = std::chrono::steady_clock::now();
    RouteProfileReport local;
    RouteProfileReport& r = report ? *report : local;
    r = {};
    const auto& in = *line.infra;
    LineProfile profile;
    profile.edges.resize(in.edges.size());
    r.edges = in.edges.size();
    r.route_limit_kmh = route_limit > 0.0f ? static_cast<int>(std::lround(route_limit * 3.6f)) : 0;

    simulation::SpeedLimits limits(network, route_limit);
    limits.set_without_tolerance(true);
    r.posts = limits.posts().size();
    std::map<std::uint32_t, std::vector<const simulation::SpeedPostOnTrack*>> posts_on;
    for (const auto& post : limits.posts()) posts_on[post.node].push_back(&post);

    std::vector<char> bound(in.edges.size(), 0);
    for (const auto& [tdb, spans] : line.binding.pieces) {
        const auto* node = network.node(tdb);
        const auto on = posts_on.find(tdb);
        for (const auto& span : spans) {
            if (span.edge >= profile.edges.size() || span.to <= span.from) continue;
            bound[span.edge] = 1;
            auto& edge = profile.edges[span.edge];
            const std::int32_t length = in.edges[span.edge].length_mm;
            // A place of the TDB node as millimetres from the edge's a.
            const auto place = [&](const double offset) {
                const double along = span.forward ? offset - span.from : span.to - offset;
                return static_cast<std::int32_t>(std::clamp<std::int64_t>(std::llround(along * 1000.0), 0, length));
            };
            // The limits: between the posts that apply to this travel, the limit in force there.
            for (std::size_t d = 0; d < 2; ++d) {
                const bool forward = (d == 0) == span.forward; // the travel on the TDB node
                for (std::size_t c = 0; c < 2; ++c) {
                    const auto category = c == 0 ? simulation::TrainCategory::passenger : simulation::TrainCategory::freight;
                    std::vector<double> cuts{span.from, span.to};
                    if (on != posts_on.end())
                        for (const auto* post : on->second)
                            if (post->offset > span.from && post->offset < span.to && simulation::SpeedLimits::applies(*post, forward, category))
                                cuts.push_back(post->offset);
                    std::sort(cuts.begin(), cuts.end());
                    for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
                        if (cuts[i + 1] - cuts[i] < 1e-6) continue;
                        const float speed = limits.limit_at(tdb, (cuts[i] + cuts[i + 1]) / 2.0, forward, category);
                        const std::int32_t mm_s = speed > 0.0f ? static_cast<std::int32_t>(std::lround(speed * 1000.0f)) : 0;
                        edge.limits[d][c].push_back({std::min(place(cuts[i]), place(cuts[i + 1])), mm_s});
                    }
                }
            }
            // The grades: between the joints of the track's sections.
            std::vector<double> joints{span.from, span.to};
            if (node)
                for (const auto& section : node->sections)
                    if (section.start > span.from && section.start < span.to) joints.push_back(section.start);
            std::sort(joints.begin(), joints.end());
            bool heights = node != nullptr;
            for (std::size_t i = 0; i + 1 < joints.size() && heights; ++i) {
                const double run = joints[i + 1] - joints[i];
                if (run < 0.01) continue;
                const auto a = network.point(tdb, joints[i]);
                const auto b = network.point(tdb, joints[i + 1]);
                if (!a || !b) {
                    heights = false;
                    break;
                }
                double ppm = (b->y - a->y) / run * 1e6; // rising along the TDB node
                if (!span.forward) ppm = -ppm;
                auto whole = static_cast<std::int32_t>(std::lround(ppm / 100.0) * 100); // to 0.1 per mille
                if (std::abs(whole) > steepest_ppm) {
                    ++r.steep;
                    whole = whole > 0 ? steepest_ppm : -steepest_ppm;
                }
                r.steepest = std::max(r.steepest, std::abs(whole) / 1000.0);
                edge.grades.push_back({std::min(place(joints[i]), place(joints[i + 1])), whole});
            }
            if (!heights) {
                edge.grades.clear();
                ++r.no_height;
            }
        }
    }
    // A station's side tracks: the rules' 40 km/h where the posts leave more or say nothing.
    const std::int32_t side = side_track_kmh * 2500 / 9;
    for (const auto& station : in.stations)
        for (const auto& track : station.tracks) {
            if (main_track(track.number)) continue;
            for (const auto e : in.at(track.section).edges) {
                bool capped = false;
                for (auto& way : profile.edges[e].limits)
                    for (auto& steps : way) {
                        if (steps.empty()) steps.push_back({0, 0});
                        for (auto& step : steps)
                            if (step.value == 0 || step.value > side) {
                                step.value = side;
                                capped = true;
                            }
                    }
                r.side_capped += capped ? 1 : 0;
            }
        }
    profile.finish();
    for (std::size_t e = 0; e < profile.edges.size(); ++e) {
        if (!bound[e]) ++r.edges_unbound;
        bool unlimited = false;
        for (const auto& way : profile.edges[e].limits)
            for (const auto& steps : way) {
                r.limit_steps += steps.size();
                if (steps.empty()) unlimited = true;
                for (const auto& step : steps) {
                    if (step.value == 0) {
                        unlimited = true;
                        continue;
                    }
                    const int kmh = static_cast<int>((static_cast<std::int64_t>(step.value) * 9 + 1250) / 2500);
                    r.least_kmh = r.least_kmh == 0 ? kmh : std::min(r.least_kmh, kmh);
                    r.most_kmh = std::max(r.most_kmh, kmh);
                }
            }
        r.edges_unlimited += unlimited ? 1 : 0;
        r.grade_steps += profile.edges[e].grades.size();
    }
    r.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    return profile;
}

} // namespace openrts::signalling
