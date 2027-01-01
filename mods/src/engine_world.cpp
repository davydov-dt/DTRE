// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/mods/engine_world.hpp>

#include <openrts/formats/rolling_stock.hpp>

#include <algorithm>
#include <cmath>
#include <set>

#include <openrts/formats/signal_config.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/station_routes.hpp>
#include <openrts/simulation/track_network.hpp>

namespace openrts::mods::engine {

namespace {

constexpr double tile = 2048.0;

std::optional<Point> position_of(const simulation::TrackNetwork& network, const std::uint32_t node, const double offset) {
    if (const auto p = network.point(node, offset)) return to_point(*p);
    return std::nullopt;
}

} // namespace

Point to_point(const simulation::TrackPoint& p) {
    return {static_cast<double>(p.tile_x) * tile + p.x, p.y, static_cast<double>(p.tile_z) * tile + p.z};
}

simulation::TrackPoint to_track_point(const Point& p) {
    simulation::TrackPoint out;
    out.tile_x = static_cast<std::int32_t>(std::floor((p.x + tile / 2.0) / tile));
    out.tile_z = static_cast<std::int32_t>(std::floor((p.z + tile / 2.0) / tile));
    out.x = p.x - static_cast<double>(out.tile_x) * tile;
    out.y = p.y;
    out.z = p.z - static_cast<double>(out.tile_z) * tile;
    return out;
}

TrackPlace place_on(const simulation::TrackNetwork& network, const std::uint32_t node, const double offset, const bool forward) {
    return {.track = node, .offset = offset, .forward = forward, .position = position_of(network, node, offset)};
}

std::optional<TrackPlace> locate(const simulation::TrackNetwork& network, const Point& p) {
    const auto found = network.locate(to_track_point(p), 50.0);
    if (!found) return std::nullopt;
    return place_on(network, found->node, found->offset, true);
}

std::vector<SwitchData> switches(const simulation::TrackNetwork& network, const std::function<bool(std::uint32_t)>& locked) {
    std::vector<SwitchData> out;
    for (std::uint32_t i = 1; i < network.node_count(); ++i) {
        const auto* node = network.node(i);
        if (!node || node->kind != formats::TrackNodeKind::junction) continue;
        const auto* state = network.junction(i);
        if (!state) continue;
        SwitchData s{.id = i,
                     .branch = state->selected,
                     .branches = static_cast<std::uint32_t>(node->branch_count()),
                     .locked = locked && locked(i),
                     .held = !state->reservations.empty(),
                     .occupied = state->occupied};
        if (const auto p = network.node_position(i)) s.position = to_point(*p);
        out.push_back(std::move(s));
    }
    return out;
}

std::vector<SignalData> signals(const simulation::SignalSystem& system, const simulation::TrackNetwork& network,
                                const std::map<std::uint32_t, std::string>& names) {
    std::vector<SignalData> out;
    std::set<std::uint32_t> seen;
    for (const auto& head : system.heads()) {
        if (!head.placed || !seen.insert(head.track_item).second) continue;
        SignalData s{.id = head.track_item, .aspect = formats::to_string(head.aspect())};
        if (const auto it = names.find(head.track_item); it != names.end()) s.name = it->second;
        if (system.dispatched()) {
            if (const auto unit = system.unit_of_item(head.track_item)) {
                const auto mode = system.unit_mode(*unit);
                s.mode = mode == simulation::UnitMode::manual ? "manual" : mode == simulation::UnitMode::open ? "open" : "auto";
                s.dispatcher = system.unit_pinned(*unit);
            }
        }
        s.place = place_on(network, head.node, head.offset, head.forward);
        s.position = s.place->position;
        out.push_back(std::move(s));
    }
    return out;
}

std::vector<PlatformData> platforms(const simulation::TrackNetwork& network) {
    std::vector<PlatformData> out;
    const auto& items = network.database().items;
    for (std::uint32_t i = 1; i < network.node_count(); ++i) {
        const auto* node = network.node(i);
        if (!node || node->kind != formats::TrackNodeKind::vector) continue;
        for (const auto& a : node->items) {
            if (a.item >= items.size() || items[a.item].kind != formats::TrackItemKind::platform) continue;
            const auto& item = items[a.item];
            double length = 0.0, start = a.offset;
            if (item.linked != 0xFFFFFFFFu) {
                if (item.linked < a.item) continue; // the pair's lower item gives it
                for (const auto& b : node->items) {
                    if (b.item != item.linked) continue;
                    length = std::abs(b.offset - a.offset);
                    start = std::min(a.offset, b.offset);
                }
            }
            out.push_back({.id = a.item, .name = item.name, .station = item.station, .length = length, .place = place_on(network, i, start, true)});
        }
    }
    return out;
}

std::vector<std::string> stations(const simulation::StationRoutes& routes) {
    std::vector<std::string> out;
    for (const auto& [station, count] : routes.stations()) out.push_back(station);
    return out;
}

std::vector<StationRouteData> station_routes(const simulation::StationRoutes& routes, const std::string_view station) {
    std::vector<StationRouteData> out;
    for (const auto& r : routes.routes()) {
        if (!r.data || (!station.empty() && r.data->station != station)) continue;
        out.push_back({.id = r.data->id,
                       .name = r.data->name,
                       .station = r.data->station,
                       .from = r.data->start,
                       .to = r.data->end,
                       .flags = r.data->flags,
                       .laid = routes.path_of(r, false) != nullptr || routes.path_of(r, true) != nullptr});
    }
    return out;
}

std::optional<std::pair<double, double>> lat_lon(const Point& p, const formats::RouteGeo& route) {
    const auto t = to_track_point(p);
    const auto geo = route.geo_point(t.tile_x, t.tile_z, t.x, t.z);
    if (!geo) return std::nullopt;
    return std::pair{geo->latitude, geo->longitude};
}

std::vector<CarComponentSpec> car_components(const formats::WagonDefinition& definition) {
    std::vector<CarComponentSpec> out;
    const auto add = [&out](const std::vector<formats::CarComponentEntry>& list, const int level) {
        for (const auto& e : list) {
            CarComponentSpec spec{.level = level, .type = e.type, .fields = e.fields};
            spec.act = e.act == formats::CarComponentEntry::Act::remove ? CarComponentSpec::Act::remove
                     : e.act == formats::CarComponentEntry::Act::set    ? CarComponentSpec::Act::set
                                                                        : CarComponentSpec::Act::add;
            out.push_back(std::move(spec));
        }
    };
    add(definition.pack_components, 1);
    add(definition.components, 2);
    return out;
}

} // namespace openrts::mods::engine
