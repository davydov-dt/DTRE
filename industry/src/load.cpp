// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/industry/load.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include <openrts/signalling/derive_stations.hpp>
#include <openrts/simulation/track_attach.hpp>

namespace openrts::industry {

namespace {

// The game's reach (viewer/src/cargo_view.cpp).
constexpr double crane_round_reach = 15.0; // m: a crane without an area, at least
constexpr double platform_side = 4.5;      // m from a platform's, a trestle's point to the track
constexpr double loader_side = 3.0;        // m from a loader's

} // namespace

std::vector<PlacedPickup> placed_pickups(const std::vector<assets::RoutePickup>& pickups, const simulation::TrackNetwork& network) {
    std::vector<PlacedPickup> out;
    out.reserve(pickups.size());
    for (const auto& pickup : pickups) {
        const auto& d = pickup.description;
        const bool crane = d.type == 12 || d.type == 14 || d.type == 15;
        PlacedPickup placed{.description = d, .tile_x = pickup.tile_x, .tile_z = pickup.tile_z, .uid = pickup.uid};
        std::vector<std::array<float, 3>> points;
        double reach = loader_side;
        if (crane && d.area) {
            // A car's middle inside the area: circles along its longer side.
            const auto& low = d.area->low;
            const auto& high = d.area->high;
            // Two kilometres at most: a broken model is not to be walked for minutes.
            const float wide = (std::min)(2000.0f, high[0] - low[0]), deep = (std::min)(2000.0f, high[2] - low[2]);
            const float side = (std::min)(wide, deep), along = (std::max)(wide, deep);
            reach = side / 2.0;
            const int steps = (std::max)(0, static_cast<int>(std::floor((along - side) / 5.0f)));
            for (int i = 0; i <= steps; ++i) {
                const float at = steps == 0 ? 0.0f : (along - side) * (static_cast<float>(i) / static_cast<float>(steps) - 0.5f);
                const float x = (low[0] + high[0]) / 2 + (wide >= deep ? at : 0.0f);
                const float z = (low[2] + high[2]) / 2 + (wide >= deep ? 0.0f : at);
                points.push_back({x, 0.0f, z});
            }
        } else {
            points = d.points;
            if (points.empty()) points.push_back({0.0f, 0.0f, 0.0f});
            if (crane && d.type != 15) reach = (std::max)(crane_round_reach, d.length / 2.0);
            else if (d.length > 0.0f || d.type == 13 || d.type == 15 || d.type == 16) reach = platform_side;
        }
        for (const auto& point : points) {
            const auto at = pickup.place(point);
            const simulation::TrackPoint from{.tile_x = at.tile_x, .tile_z = at.tile_z, .x = at.x, .y = at.y, .z = at.z};
            for (const auto& a : simulation::track_attachments(network, from, reach)) {
                const bool known = std::any_of(placed.feet.begin(), placed.feet.end(),
                                               [&](const auto& f) { return f.at.node == a.node && std::abs(f.at.offset - a.offset) < 1.0; });
                if (known) continue;
                placed.feet.push_back({.at = {a.node, a.offset},
                                       .distance = a.distance,
                                       .x = a.foot.tile_x * simulation::tile_size + a.foot.x,
                                       .z = a.foot.tile_z * simulation::tile_size + a.foot.z});
            }
        }
        out.push_back(std::move(placed));
    }
    return out;
}

std::vector<LabelledTrack> labelled_tracks(const simulation::TrackNetwork& network, const formats::RouteDatabase& database) {
    const auto track = signalling::route_track(network, database);
    std::vector<LabelledTrack> out;
    out.reserve(track.marks.size());
    for (const auto& mark : track.marks) {
        LabelledTrack labelled{.text = mark.text, .platform = mark.kind == signalling::RouteTrack::Mark::Kind::platform, .station = mark.station};
        for (const auto& span : mark.spans)
            if (span.piece < track.pieces.size()) labelled.spans.push_back({track.pieces[span.piece].tdb, span.from, span.to});
        out.push_back(std::move(labelled));
    }
    return out;
}

Industries load_industries(const std::vector<assets::RoutePickup>& pickups, const simulation::TrackNetwork& network, const formats::RouteDatabase& database,
                           const formats::CargoKinds& kinds, const std::vector<formats::CargoObject>& objects) {
    if (pickups.empty()) return {};
    return Industries(network, placed_pickups(pickups, network), labelled_tracks(network, database), kinds, objects);
}

Industries load_industries(const core::Vfs& vfs, const core::VirtualPath& route, const simulation::TrackNetwork& network,
                           const formats::RouteDatabase& database, const formats::CargoKinds& kinds, const std::vector<formats::CargoObject>& objects) {
    return load_industries(assets::route_pickups(vfs, route), network, database, kinds, objects);
}

std::shared_ptr<const RouteIndustries> load_route_industries(const core::Vfs& vfs, const core::VirtualPath& route, const simulation::TrackNetwork& network,
                                                             const formats::RouteDatabase& database, const std::vector<assets::RoutePickup>& pickups) {
    auto out = std::make_shared<RouteIndustries>();
    if (pickups.empty()) return out;
    out->kinds = formats::load_cargo_kinds(vfs);
    out->descriptions = formats::load_cargo_descriptions(vfs);
    out->objects = formats::load_cargo_objects(vfs, route);
    out->industries = load_industries(pickups, network, database, out->kinds, out->objects);
    return out;
}

} // namespace openrts::industry
