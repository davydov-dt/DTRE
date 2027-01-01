// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Where a route's tracks have no overhead wire (include/openrts/signalling/route_wire.hpp).

#include <openrts/signalling/route_wire.hpp>

#include <openrts/simulation/electrification.hpp>

#include <algorithm>
#include <cstddef>
#include <numeric>
#include <set>
#include <utility>

namespace openrts::signalling {

namespace {

using Runs = std::vector<std::array<double, 2>>;

constexpr double touch = 0.5; // metres: a run this near a piece's end reaches it

// The runs of a piece not in `runs`.
Runs others(const Runs& runs, const double length) {
    Runs out;
    double at = 0.0;
    for (const auto& r : runs) {
        if (r[0] - at > touch) out.push_back({at, r[0]});
        at = std::max(at, r[1]);
    }
    if (length - at > touch) out.push_back({at, length});
    return out;
}

void add_run(Runs& runs, const std::array<double, 2> run) {
    runs.push_back(run);
    std::sort(runs.begin(), runs.end());
    Runs merged;
    for (const auto& r : runs) {
        if (!merged.empty() && r[0] <= merged.back()[1] + touch) merged.back()[1] = std::max(merged.back()[1], r[1]);
        else merged.push_back(r);
    }
    runs = std::move(merged);
}

// The runs joined over the switches: every run with its group's metres, and whether the group has a
// whole piece from a switch to an end of track.
struct Grouped {
    std::size_t piece = 0;
    std::array<double, 2> run{};
    double metres = 0.0;
    bool dead_end = false;
};

std::vector<Grouped> grouped(const RouteTrack& track, const std::vector<Runs>& runs) {
    std::vector<Grouped> all;
    for (std::size_t p = 0; p < runs.size(); ++p)
        for (const auto& r : runs[p]) all.push_back({p, r});
    std::vector<std::size_t> parent(all.size());
    std::iota(parent.begin(), parent.end(), std::size_t{0});
    const auto root = [&](std::size_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    std::vector<std::size_t> at_node(track.nodes.size(), all.size()); // a run that reaches the node
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& piece = track.pieces[all[i].piece];
        const auto join = [&](const std::uint32_t node) {
            if (at_node[node] == all.size()) at_node[node] = i;
            else parent[root(i)] = root(at_node[node]);
        };
        if (all[i].run[0] <= touch) join(piece.a);
        if (all[i].run[1] >= piece.length - touch) join(piece.b);
    }
    std::vector<double> metres(all.size(), 0.0);
    std::vector<char> dead_end(all.size(), 0);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& piece = track.pieces[all[i].piece];
        metres[root(i)] += all[i].run[1] - all[i].run[0];
        const bool whole = all[i].run[0] <= touch && all[i].run[1] >= piece.length - touch;
        if (whole && track.nodes[piece.a].junction != track.nodes[piece.b].junction) dead_end[root(i)] = 1;
    }
    for (std::size_t i = 0; i < all.size(); ++i) {
        all[i].metres = metres[root(i)];
        all[i].dead_end = dead_end[root(i)] != 0;
    }
    return all;
}

} // namespace

void smooth_bare(const RouteTrack& track, std::vector<std::vector<std::array<double, 2>>>& bare) {
    bare.resize(track.pieces.size());
    // The wire's gaps.
    std::vector<Runs> kept(bare.size());
    for (const auto& g : grouped(track, bare))
        if (g.metres >= shortest_bare || g.dead_end) kept[g.piece].push_back(g.run);
    bare = std::move(kept);
    // The wire's ends past a switch.
    for (std::size_t p = 0; p < bare.size(); ++p) {
        if (bare[p].empty()) continue;
        const auto& piece = track.pieces[p];
        if (bare[p].front()[0] < shortest_bare && track.nodes[piece.a].junction) bare[p].front()[0] = 0.0;
        if (piece.length - bare[p].back()[1] < shortest_bare && track.nodes[piece.b].junction) bare[p].back()[1] = piece.length;
    }
    // A scrap of wire among tracks without one.
    std::vector<Runs> wired(bare.size());
    for (std::size_t p = 0; p < bare.size(); ++p) wired[p] = others(bare[p], track.pieces[p].length);
    for (const auto& g : grouped(track, wired))
        if (g.metres < shortest_bare) add_run(bare[g.piece], g.run);
}

void add_unfed(const RouteTrack& track, const std::vector<Runs>& idle, std::vector<Runs>& bare) {
    bare.resize(track.pieces.size());
    std::vector<char> fed(track.nodes.size(), 0); // a fed wire reaches the node
    std::vector<Runs> live(track.pieces.size());
    for (std::size_t p = 0; p < track.pieces.size(); ++p) {
        const auto& piece = track.pieces[p];
        auto taken = bare[p];
        if (p < idle.size())
            for (const auto& r : idle[p]) add_run(taken, r);
        live[p] = others(taken, piece.length);
        if (live[p].empty()) continue;
        if (live[p].front()[0] <= touch) fed[piece.a] = 1;
        if (live[p].back()[1] >= piece.length - touch) fed[piece.b] = 1;
    }
    // The idle wire's runs, joined over the nodes, and the places where a fed wire touches each group.
    struct Run {
        std::size_t piece = 0;
        std::array<double, 2> run{};
    };
    std::vector<Run> all;
    for (std::size_t p = 0; p < std::min(idle.size(), track.pieces.size()); ++p)
        for (const auto& r : idle[p]) all.push_back({p, r});
    std::vector<std::size_t> parent(all.size());
    std::iota(parent.begin(), parent.end(), std::size_t{0});
    const auto root = [&](std::size_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    std::vector<std::size_t> at_node(track.nodes.size(), all.size());
    std::vector<std::pair<std::size_t, std::uint32_t>> nodes; // a run and a node it reaches
    std::vector<std::size_t> touched(all.size(), 0);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& piece = track.pieces[all[i].piece];
        const auto reach = [&](const std::uint32_t node) {
            nodes.emplace_back(i, node);
            if (at_node[node] == all.size()) at_node[node] = i;
            else parent[root(i)] = root(at_node[node]);
        };
        if (all[i].run[0] <= touch) reach(piece.a);
        if (all[i].run[1] >= piece.length - touch) reach(piece.b);
    }
    for (std::size_t i = 0; i < all.size(); ++i)
        for (const auto& r : live[all[i].piece]) {
            if (std::abs(r[1] - all[i].run[0]) <= touch) ++touched[root(i)];
            if (std::abs(r[0] - all[i].run[1]) <= touch) ++touched[root(i)];
        }
    std::set<std::uint32_t> counted;
    for (const auto& [i, node] : nodes)
        if (fed[node] && counted.insert(node).second) ++touched[root(i)];
    std::vector<double> metres(all.size(), 0.0);
    for (std::size_t i = 0; i < all.size(); ++i) metres[root(i)] += all[i].run[1] - all[i].run[0];
    for (std::size_t i = 0; i < all.size(); ++i)
        if (touched[root(i)] < 2 && metres[root(i)] >= shortest_bare) add_run(bare[all[i].piece], all[i].run);
}

RouteWire route_wire(const RouteTrack& track, const simulation::Electrification& line) {
    using Mode = simulation::Electrification::Mode;
    RouteWire out;
    switch (line.mode()) {
    case Mode::none: out.cover = diagram::WireCover::none; return out;
    case Mode::single_type:
    case Mode::by_engine: out.cover = diagram::WireCover::whole; return out;
    case Mode::sections: break;
    }
    std::vector<Runs> bare(track.pieces.size()), idle(track.pieces.size());
    for (std::size_t p = 0; p < track.pieces.size(); ++p) {
        const auto& piece = track.pieces[p];
        if (piece.length <= 0.0) continue;
        const auto stretches = line.stretches(piece.tdb);
        if (stretches.empty()) bare[p].push_back({0.0, piece.length}); // not in the .electrodb: no wire
        for (const auto& s : stretches)
            if (s.state == simulation::LineState::no_wire) add_run(bare[p], {s.from, std::min(s.to, piece.length)});
            else if (s.state == simulation::LineState::dead && s.section < 0 && !s.own) add_run(idle[p], {s.from, std::min(s.to, piece.length)});
    }
    add_unfed(track, idle, bare);
    smooth_bare(track, bare);
    out.cover = diagram::WireCover::parts;
    for (std::size_t p = 0; p < track.pieces.size(); ++p)
        if (!bare[p].empty()) out.bare[track.pieces[p].tdb] = std::move(bare[p]);
    return out;
}

} // namespace openrts::signalling
