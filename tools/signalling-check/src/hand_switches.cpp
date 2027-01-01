// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "hand_switches.hpp"

#include <openrts/formats/route_database.hpp>
#include <openrts/signalling/derive_stations.hpp>
#include <openrts/simulation/track_network.hpp>

#include <cstdio>
#include <map>
#include <set>

namespace openrts::tools {

int hand_switches_report(core::Vfs& vfs, const std::string& name, const bool list) {
    const auto route = core::VirtualPath::parse("ROUTES/" + name);
    std::string error;
    const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
    if (!network) {
        std::printf("%s: the route's track does not load: %s\n", name.c_str(), error.c_str());
        return 1;
    }
    const auto track = signalling::route_track(*network, formats::load_route_database(vfs, *route));
    const auto stations = signalling::derive_stations(track, *network, formats::load_route_database(vfs, *route));
    // By node: the station whose area holds it.
    std::map<std::uint32_t, const signalling::DerivedStation*> of;
    for (const auto& st : stations.stations)
        for (const auto& sp : st.area) {
            const auto& p = track.pieces[sp.piece];
            if (sp.from < 0.5) of[p.a] = &st;
            if (sp.to > p.length - 0.5) of[p.b] = &st;
        }
    std::map<std::uint32_t, const signalling::StationWorks*> works;
    for (const auto& w : stations.works)
        for (const auto v : w.switches) works[v] = &w;
    struct Count {
        std::size_t all = 0, hand = 0;
    };
    std::map<std::string, Count> by_station;
    std::size_t hand = 0, all = 0;
    for (std::uint32_t v = 0; v < track.nodes.size(); ++v) {
        const auto& n = track.nodes[v];
        if (!n.junction) continue;
        const auto it = of.find(v);
        if (const auto w = works.find(v); w != works.end()) {
            if (list) std::printf("works|%s|%s|TDB %u|%.0f %.0f|%s\n", w->second->name.c_str(), w->second->station.c_str(), n.tdb, n.x, n.z, n.by_hand ? "ManualJunctionShape" : "");
            if (it == of.end()) continue;
            std::printf("  TWICE: TDB %u of %s in %s\n", n.tdb, w->second->name.c_str(), it->second->name.c_str());
        }
        auto& c = by_station[it == of.end() ? "(no station)" : it->second->name];
        ++c.all;
        ++all;
        if (!n.by_hand) continue;
        ++c.hand;
        ++hand;
        if (list) std::printf("hand|%s|TDB %u|%.0f %.0f\n", it == of.end() ? "-" : it->second->name.c_str(), n.tdb, n.x, n.z);
    }
    std::printf("%s: switches %zu, ManualJunctionShape %zu\n", name.c_str(), all, hand);
    for (const auto& w : stations.works) {
        std::size_t made = 0;
        for (const auto v : w.switches) made += track.nodes[v].by_hand ? 1 : 0;
        std::printf("  works «%s» of «%s»: switches %zu, of them ManualJunctionShape %zu\n", w.name.c_str(), w.station.c_str(), w.switches.size(), made);
    }
    if (!list) return 0;
    for (const auto& [station, c] : by_station)
        if (c.hand != 0) std::printf("  %s: %zu of %zu\n", station.c_str(), c.hand, c.all);
    return 0;
}

} // namespace openrts::tools
