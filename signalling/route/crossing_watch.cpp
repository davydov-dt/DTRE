// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The level crossings' states for the consoles (include/openrts/signalling/crossing_watch.hpp).

#include <openrts/signalling/crossing_watch.hpp>

#include <openrts/formats/route_world.hpp>
#include <openrts/simulation/crossings.hpp>
#include <openrts/simulation/speed_limits.hpp>
#include <openrts/simulation/track_network.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>

namespace openrts::signalling {
namespace {

// How a ДСП tells one crossing from another: by the sections under it, "2СП, 4СП"; where they all are pieces of track
// the graph has numbered for itself ("К1999"), by the signals beside them, "у М3, М7"; with none, by those numbers.
// Two are enough: a road over a whole throat has ten.
std::string road_name(const Infrastructure& infra, const std::vector<SectionId>& sections, const StationId station) {
    constexpr std::string_view own = "К";
    const auto numbered = [&](const std::string& name) { return name.size() > own.size() && name.starts_with(own) && name[own.size()] >= '0' && name[own.size()] <= '9'; };
    std::vector<std::string> names, beside, numbers;
    for (const auto id : sections) (numbered(infra.at(id).name) ? numbers : names).push_back(infra.at(id).name);
    if (names.empty() && station != StationId::none)
        for (const auto signal : infra.at(station).signals) {
            const auto& s = infra.at(signal);
            const auto near = [&](const SectionId id) { return id != SectionId::none && std::find(sections.begin(), sections.end(), id) != sections.end(); };
            if (near(s.behind) || near(s.ahead)) beside.push_back(s.name);
        }
    const bool by_signals = names.empty() && !beside.empty();
    const auto& of = !names.empty() ? names : by_signals ? beside : numbers;
    std::string out = by_signals ? "у " : "";
    for (std::size_t i = 0; i < of.size() && i < 2; ++i) out += (i == 0 ? "" : ", ") + of[i];
    if (!by_signals && of.size() > 2) out += "…";
    return out;
}

} // namespace

struct CrossingWatch::Impl {
    simulation::SpeedLimits limits;
    simulation::CrossingSystem system;
    std::vector<std::vector<std::uint32_t>> objects; // by crossing: its objects in the system
    diagram::CrossingStates states;

    Impl(const simulation::TrackNetwork& network, const float route_limit) : limits(network, route_limit), system(network) {}
};

double CrossingWatch::notice(const std::size_t crossing) const {
    double most = 0.0;
    if (crossing < impl_->objects.size())
        for (const auto uid : impl_->objects[crossing])
            if (const auto* info = impl_->system.info(uid)) most = std::max(most, info->approach_length);
    return most;
}

std::vector<RoadCrossing> road_crossings(const simulation::TrackNetwork& network, const std::span<const RouteCrossing> crossings,
                                         const std::span<const formats::WorldObjectPlacement> world, const Infrastructure& infra, const RouteBinding& binding,
                                         const float route_limit) {
    const CrossingWatch rule(network, crossings, world, route_limit);
    std::vector<RoadCrossing> out(crossings.size());
    for (std::size_t i = 0; i < crossings.size(); ++i) {
        auto& road = out[i];
        road.notice_mm = static_cast<std::int32_t>(std::lround(rule.notice(i) * 1000.0));
        std::vector<SectionId> sections;
        for (const auto& place : crossings[i].places) {
            const auto edge = binding.edge_at(place.tdb, place.metres);
            const auto pieces = binding.pieces.find(place.tdb);
            if (edge >= infra.edges.size() || pieces == binding.pieces.end()) continue;
            const auto span = std::find_if(pieces->second.begin(), pieces->second.end(), [&](const RouteBinding::Span& s) { return s.edge == edge; });
            if (span == pieces->second.end()) continue;
            const double share = span->to > span->from ? std::clamp((place.metres - span->from) / (span->to - span->from), 0.0, 1.0) : 0.5;
            const double from_a = static_cast<double>(infra.edges[edge].length_mm) * (span->forward ? share : 1.0 - share);
            road.places.push_back({edge, static_cast<std::int32_t>(std::lround(from_a))});
            const auto section = infra.edges[edge].section;
            if (section == SectionId::none || std::find(sections.begin(), sections.end(), section) != sections.end()) continue;
            sections.push_back(section);
            const auto& s = infra.at(section);
            if (road.station == StationId::none && s.stretch == StretchId::none) road.station = s.station;
        }
        road.name = road_name(infra, sections, road.station);
    }
    return out;
}

CrossingWatch::CrossingWatch(const simulation::TrackNetwork& network, const std::span<const RouteCrossing> crossings,
                             const std::span<const formats::WorldObjectPlacement> world, const float route_limit)
    : impl_(std::make_unique<Impl>(network, route_limit)) {
    impl_->system.set_speed_limits(&impl_->limits);
    impl_->objects.resize(crossings.size());
    for (std::size_t i = 0; i < crossings.size(); ++i)
        for (const auto n : crossings[i].objects) {
            if (n >= world.size()) continue;
            auto object = world[n];
            // The world's uids are a tile's own: two tiles may have the same one.
            object.uid = static_cast<std::uint32_t>(n);
            impl_->system.add(object);
            impl_->objects[i].push_back(object.uid);
        }
}

CrossingWatch::~CrossingWatch() = default;

void CrossingWatch::step(const std::span<const simulation::CrossingTrain> trains, const double elapsed) {
    impl_->system.step(trains, elapsed);
    impl_->states.clear();
    for (std::size_t i = 0; i < impl_->objects.size(); ++i) {
        // Closed when a side of it is.
        auto most = simulation::CrossingState::open;
        for (const auto uid : impl_->objects[i])
            if (const auto* info = impl_->system.info(uid)) most = std::max(most, info->state);
        if (most == simulation::CrossingState::open) continue;
        impl_->states.emplace(static_cast<int>(i), most == simulation::CrossingState::closed ? diagram::CrossingState::closed : diagram::CrossingState::closing);
    }
}

const diagram::CrossingStates& CrossingWatch::states() const noexcept {
    return impl_->states;
}

std::optional<std::array<std::uint32_t, 2>> switch_branches(const simulation::TrackNetwork& network, const RouteBinding& binding, const std::size_t sw) {
    if (sw >= binding.switch_junction.size() || sw >= binding.switch_ways.size()) return std::nullopt;
    const auto* node = network.node(binding.switch_junction[sw]);
    if (!node || node->kind != formats::TrackNodeKind::junction) return std::nullopt;
    const auto& ways = binding.switch_ways[sw];
    // A way joined to the junction by both its ends names no branch.
    if (ways[0] == ways[1]) return std::nullopt;
    std::optional<std::uint32_t> plus, minus;
    for (std::size_t k = 1; k < node->pins.size(); ++k) {
        if (node->pins[k].node == ways[0]) plus = static_cast<std::uint32_t>(k - 1);
        if (node->pins[k].node == ways[1]) minus = static_cast<std::uint32_t>(k - 1);
    }
    if (!plus || !minus) return std::nullopt;
    return std::array{*plus, *minus};
}

} // namespace openrts::signalling
