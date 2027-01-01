// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <optional>
#include <string>
#include <vector>

#include <openrts/formats/train_path.hpp>
#include <openrts/simulation/track_network.hpp>

// A train's path on the network (docs/paths.md). RTS keeps a path as the
// list of its .pat points: the start, every junction it passes with the
// branch it takes, and waiting / reverse / end points (0x4886EC loads it,
// 0x48BBF0 re-routes between points when Track control edits it). openRTS
// keeps the editable points (PathPlan) and resolves them to legs of track
// (TrainRoute) that the dispatcher reserves and drivers follow.
namespace openrts::simulation {

// A place on a vector node and a travel direction along it.
struct TrackLocation {
    std::uint32_t node{};
    double offset{};
    bool forward = true;
};

enum class PlanPointKind : std::uint8_t {
    via,     // a point the path runs through (a .pat point between junctions)
    wait,    // stop and wait
    reverse, // stop and go back
    end,     // the path ends here
};

// One point of a path after its start (RTS path points: Track control's
// "Place waiting / reverse / end point").
struct PlanPoint {
    PlanPointKind kind = PlanPointKind::via;
    std::uint32_t node{};
    double offset{};
    float wait{}; // s, waiting points
    // How the way from the previous point gets here. `through`: junctions to
    // pass in this order (a .pat lists every one); empty: the shortest way.
    // `branches`: the branch to take at a facing junction (Track control's
    // "Switch junction"), overriding the shortest way.
    std::vector<std::uint32_t> through;
    std::map<std::uint32_t, std::uint32_t> branches;
    // Vector nodes the way must not run onto (other trains standing there;
    // the server's routes), but for the point's own node.
    std::set<std::uint32_t> avoid;
    // Instead of `through`, for a .pat made for another version of the route
    // (plan_from_path): the places it lists on the way here, in order, each
    // as the nodes that lie there now (tracks, a junction). The way passes as
    // many of them as it can; a place left out is counted (TrainRoute::missed).
    // `branches` are then preferred, not kept to.
    std::vector<std::vector<std::uint32_t>> places;
    // The way it is passed along its node; empty: whichever is nearer
    // (order_points sets it).
    std::optional<bool> forward;
};

// An editable train path.
struct PathPlan {
    std::string name;
    TrackLocation start;
    std::vector<PlanPoint> points;
};

// A junction the route passes.
struct RouteJunction {
    std::uint32_t junction{};
    std::uint32_t branch{}; // taken (facing) or arrived from (trailing)
    bool facing = true;
    double distance{};      // along the leg
    std::size_t point{};    // the plan point the way runs to (its `branches`)
};

// A stretch of one vector node in the travel direction.
struct RouteSpan {
    std::uint32_t node{};
    bool forward = true;
    double from{}, to{}; // node offsets, in travel order
    double start{};      // leg distance at `from`
    [[nodiscard]] double length() const noexcept { return forward ? to - from : from - to; }
};

enum class RouteMarkKind : std::uint8_t { via, wait, reverse, end };

struct RouteMark {
    RouteMarkKind kind = RouteMarkKind::via;
    double distance{};  // along the leg
    float wait{};
    std::size_t point{}; // index into PathPlan::points
};

// The way reserved for a train on its path: the metres ahead of the end the
// path leads by, and which end that is. Not always the end the train last
// moved by: standing at a reverse point, or coupled to cars ahead of it, it
// goes on the other way.
struct ReservedWay {
    double ahead{};
    bool front_leads = true; // the train's front (car 0) leads
};

// One run in one direction; a reverse point ends a leg.
struct RouteLeg {
    std::vector<RouteSpan> spans;
    std::vector<RouteJunction> junctions; // by distance
    std::vector<RouteMark> marks;         // by distance; the last ends the leg
    [[nodiscard]] double length() const noexcept;
    // Leg distance of (node, offset), searching from span `hint`; nothing
    // when the place is not on the leg. `span` receives the span index.
    [[nodiscard]] std::optional<double> locate(std::uint32_t node, double offset, std::size_t hint = 0,
                                               std::size_t* span = nullptr) const;
    // The place at a leg distance (clamped to the leg).
    [[nodiscard]] std::optional<TrackLocation> at(double distance) const;
};

struct TrainRoute {
    std::string name;
    std::vector<RouteLeg> legs;
    std::string error;
    // Its number: build_route gives each route it makes a new one (0: not
    // made by it), a copy keeps it. What was worked out for a route is told
    // apart by this, not by the route's address: an edited path has its new
    // route where the old one lay (testers 2026-12-25: the САВПЭ kept the
    // stops of the path's first version).
    std::uint64_t made = 0;
    // A path made for another version of the route: its places
    // (PlanPoint::places) and how many of them the way does not pass.
    std::size_t places = 0;
    std::size_t missed = 0;
    [[nodiscard]] bool ok() const noexcept { return error.empty() && !legs.empty(); }
};

// Resolves the plan on the network: each way between points is the
// shortest (or the listed junctions, or the chosen branches).
[[nodiscard]] TrainRoute build_route(const TrackNetwork& network, const PathPlan& plan);

// A plan of one run whose points to pass were marked on a map, in whatever
// order: the same points in the order, and each passed the way along its
// track, that make the whole way the shortest (build_route's costs), the
// marked order kept when it is as short. Testers 2026-12-27 (Киевский ход):
// a point past Нара was marked first, then one on a side track of Нара, and
// the way was asked for in that order: none, or 390 km through the loop at
// the far end of the route and back. The end's `branches` and `avoid` are
// every point's. The plan as it was: no point to pass, more than
// `most_ordered_points` of them, a point that is not a plain one (a wait, a
// reverse, `through`, `places`), or no order that leads there.
inline constexpr std::size_t most_ordered_points = 10;
[[nodiscard]] PathPlan order_points(const TrackNetwork& network, PathPlan plan);
// The numbers of marked places as a leg passes them, from 1 (the maps'
// marks); those not on it come after, in the order they were marked in.
[[nodiscard]] std::vector<std::size_t> passing_numbers(const RouteLeg& leg, const std::vector<TrackLocation>& places);

// A .pat as a plan (RTS 0x4886EC): TrackPDPs of kind 2 are junctions (the
// junction node at that position), others are points on the track; the
// first point is the start, the last the end; node flags give waiting and
// reverse points. The start direction is the one that reaches the path's
// second point.
[[nodiscard]] std::optional<PathPlan> plan_from_path(const TrackNetwork& network, const formats::TrainPath& path,
                                                     std::string* error = nullptr);

// The route as a .pat (Track control's "Save path as"): the start, every
// junction passed and every plan point, in order.
[[nodiscard]] formats::TrainPath path_from_route(const TrackNetwork& network, const PathPlan& plan,
                                                 const TrainRoute& route);

// Where the route passes within `tolerance` m of a world point: per leg the
// nearest place on it (leg, leg distance), in the route's order (a
// scenario's block point lies on its NumPassed-th one).
struct RouteCrossing {
    std::size_t leg{};
    double distance{};
    double off{}; // m from the point
};
[[nodiscard]] std::vector<RouteCrossing> route_crossings(const TrackNetwork& network, const TrainRoute& route, const TrackPoint& point,
                                                         double tolerance = 10.0);

// Why no way leads from one place to another in one run (build_route's "no
// way"; the map editor's train paths). `faces`: the train is at `from`
// facing the way `from` runs; else it may start either way.
// - gap: the two are on tracks nothing joins: `from`, `to` the ends of the
//   one and of the other nearest each other, `distance` metres apart (a
//   track with no end, a ring: the place itself).
// - turn: they are joined, but the train would have to run past a switch
//   and come back: `from` the switch, `turn` the place just past it on the
//   track it would turn on, `to` that place's.
// - turns: joined, with more than one such turn between them.
struct RouteBreak {
    enum class Kind : std::uint8_t { gap, turn, turns } kind = Kind::gap;
    TrackPoint from, to;
    double distance{};
    std::uint32_t from_node{}, to_node{}; // gap: the ends' nodes; turn: the junction and the track past it
    std::optional<TrackLocation> turn;
};
[[nodiscard]] RouteBreak find_break(const TrackNetwork& network, const TrackLocation& from, const TrackLocation& to, bool faces = false);

// The junction node whose world position is within `tolerance` metres of
// `point` (RTS 0x47E700 matches .pat junction points this way).
[[nodiscard]] std::optional<std::uint32_t> junction_near(const TrackNetwork& network, const TrackPoint& point,
                                                         double tolerance = 3.0);

} // namespace openrts::simulation
