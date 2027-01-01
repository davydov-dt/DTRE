// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/train_route.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <limits>
#include <queue>
#include <set>

namespace openrts::simulation {
namespace {

struct Step {
    std::uint32_t junction{};
    bool facing = true;
    std::uint32_t branch{};
};

// One way out of a vector node to the next vector node.
struct Transition {
    std::uint32_t node{};
    bool forward = true;
    double offset{}; // where it enters the new node
    std::vector<Step> steps;
};

// Every way out of vector node `from` at its start (end 0) or end (end 1),
// through any chain of junctions: all branches of a facing junction (only
// the chosen one when `branches` names it), the trunk of a trailing one.
// Pins as in TrackTraveller: to a vector node 1 = its start, 0 = its end;
// to a junction 1 = the trunk side, 0 = a branch side.
void transitions(const TrackNetwork& network, const std::uint32_t from, const int end,
                 const std::map<std::uint32_t, std::uint32_t>& branches, std::vector<Transition>& out) {
    const auto* node = network.node(from);
    if (!node || node->pins.size() < 2) return;
    std::vector<Step> steps;
    const std::function<void(const formats::TrackPin&, std::uint32_t, bool, int, int)> walk =
        [&](const formats::TrackPin& pin, const std::uint32_t previous, const bool previous_is_vector, const int previous_end,
            const int depth) {
            if (depth > 32) return;
            const auto* target = network.node(pin.node);
            if (!target) return;
            switch (target->kind) {
            case formats::TrackNodeKind::vector:
                out.push_back({target->index, pin.direction == 1, pin.direction == 1 ? 0.0 : target->length, steps});
                return;
            case formats::TrackNodeKind::end:
                return;
            case formats::TrackNodeKind::junction: {
                if (target->pins.size() < 2) return;
                if (pin.direction == 1) {
                    const auto forced = branches.find(target->index);
                    for (std::uint32_t b = 0; b + 1 < target->pins.size(); ++b) {
                        if (forced != branches.end() && forced->second != b) continue;
                        steps.push_back({target->index, true, b});
                        walk(target->pins[1 + b], target->index, false, 0, depth + 1);
                        steps.pop_back();
                    }
                } else {
                    std::optional<std::uint32_t> arrived;
                    for (std::size_t k = 1; k < target->pins.size(); ++k) {
                        const auto& back = target->pins[k];
                        if (back.node != previous) continue;
                        if (previous_is_vector && back.direction != static_cast<std::uint32_t>(previous_end == 1 ? 0 : 1)) {
                            continue;
                        }
                        arrived = static_cast<std::uint32_t>(k - 1);
                        break;
                    }
                    if (!arrived) return;
                    steps.push_back({target->index, false, *arrived});
                    walk(target->pins[0], target->index, false, 0, depth + 1);
                    steps.pop_back();
                }
                return;
            }
            }
        };
    walk(node->pins[static_cast<std::size_t>(end)], from, true, end, 0);
}

// The way between two places, ready to append to a leg.
struct Way {
    std::vector<RouteSpan> spans; // `start` relative to the way's start
    std::vector<std::pair<Step, double>> junctions;
    TrackLocation arrival;
    double length{};
    double cost{};        // what it was chosen by
    std::size_t missed{}; // of the plan point's places
};

// A facing junction taken off its main route costs this much more than
// its length, m. Measured on the installed routes (openrts-path-check
// --replan: every .pat planned again from its start and end only): without
// it 2 457 of the authors' 4 781 junction passes come out the same, with
// 25 m 3 401, with 100 m 3 409, with 300 m 3 427 (the rest are mostly the
// station tracks the authors chose). Penalising running over a node that has
// signals for the other direction only (the other track of a double line)
// made it worse on some routes and better on others, so it is not used.
constexpr double diverging_cost = 100.0;

// A place of PlanPoint::places the way does not pass costs this much, m: a
// path of another version of the route may have a place where no track leads
// on now, which must not send the way round over other lines.
constexpr double missed_place_cost = 500.0;

// How near a track lies to a place of a path to be the one it was on, m:
// under half the gap between station tracks (4.5 m and more); past a switch
// both branches.
constexpr double place_tolerance = 1.5;

// Way from `from` to (node, offset), arriving in any direction: the
// cheapest, a facing junction off its main route costing `diverging_cost`
// more (straight through a station and on the line's own track rather than
// a marginally shorter way over crossovers). RTS re-routes between Track
// control's points along the junctions' main routes (0x48BBF0). With
// `rules.through` the way must pass exactly those junctions in order;
// `furthest`: the most of them any way passed, whether or not one was found.
// With `rules.places` it passes them in order as far as it can
// (missed_place_cost).
std::optional<Way> find_way(const TrackNetwork& network, const TrackLocation& from, const std::uint32_t target_node,
                            const double target_offset, const PlanPoint& rules, std::size_t* furthest = nullptr) {
    const auto* start = network.node(from.node);
    const auto* goal = network.node(target_node);
    if (!start || !goal || start->kind != formats::TrackNodeKind::vector || goal->kind != formats::TrackNodeKind::vector) {
        return std::nullopt;
    }
    const auto& through = rules.through;
    // How far along `through` a transition gets from k; nothing if it breaks the list.
    const auto advance = [&](const std::vector<Step>& steps, std::size_t k) -> std::optional<std::size_t> {
        if (through.empty()) return k;
        for (const auto& step : steps) {
            if (k >= through.size() || through[k] != step.junction) return std::nullopt;
            ++k;
        }
        if (furthest) *furthest = (std::max)(*furthest, k);
        return k;
    };
    // The places a node of the way passes: how many of the list are behind
    // it then, from `k`. `skip`: when the next one does not lie on it, the
    // nearest later one that does, those between missed.
    const auto& places = rules.places;
    const auto pass = [&](const std::uint32_t node, std::size_t& k, std::size_t& missed, const bool skip) {
        const auto on = [&](const std::size_t i) { return std::ranges::find(places[i], node) != places[i].end(); };
        if (skip && k < places.size() && !on(k)) {
            auto later = k + 1;
            while (later < places.size() && !on(later)) ++later;
            if (later >= places.size()) return;
            missed += later - k;
            k = later;
        }
        while (k < places.size() && on(k)) ++k;
    };

    struct State {
        std::uint32_t node{};
        bool forward = true;
        std::size_t k{};
        double entry{}; // offset where the way enters the node
        double distance{};
        std::ptrdiff_t parent = -1;
        std::vector<Step> steps; // junctions passed to get here
        std::size_t missed{};    // places left out
    };
    std::vector<State> states;
    using Entry = std::pair<double, std::size_t>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> open;
    std::map<std::tuple<std::uint32_t, bool, std::size_t>, double> settled;
    std::map<std::pair<std::uint32_t, bool>, std::size_t> passed; // with places: the most of them passed on the way to a node

    double best = std::numeric_limits<double>::infinity();
    std::ptrdiff_t best_state = -2; // -1: directly on the start node
    // On the start node itself.
    if (from.node == target_node && through.empty() && rules.forward.value_or(from.forward) == from.forward) {
        const bool ahead = from.forward ? target_offset >= from.offset - 1e-6 : target_offset <= from.offset + 1e-6;
        if (ahead) {
            std::size_t k = 0, missed = 0;
            pass(from.node, k, missed, false);
            best = std::abs(target_offset - from.offset) + missed_place_cost * static_cast<double>(places.size() - k);
            best_state = -1;
        }
    }
    std::vector<Transition> out;
    const auto expand = [&](const std::uint32_t node, const bool forward, const std::size_t k, const std::size_t missed, const double leave,
                            const std::ptrdiff_t parent) {
        out.clear();
        // With places the branches are what the path took, not an order.
        static const std::map<std::uint32_t, std::uint32_t> any;
        transitions(network, node, forward ? 1 : 0, places.empty() ? rules.branches : any, out);
        for (auto& t : out) {
            if (t.node != target_node && rules.avoid.contains(t.node)) continue;
            const auto next_k = advance(t.steps, k);
            if (!next_k) continue;
            double cost = leave;
            for (const auto& step : t.steps) {
                if (!step.facing) continue;
                const auto* state = network.junction(step.junction);
                const auto taken = places.empty() ? rules.branches.end() : rules.branches.find(step.junction);
                if (taken != rules.branches.end() ? step.branch != taken->second : state && step.branch != state->main_route)
                    cost += diverging_cost;
            }
            // In order as they come; and with places left out, dearer.
            const auto arrive = [&](const bool skip) {
                std::size_t at = places.empty() ? *next_k : k, left_out = missed;
                if (!places.empty()) {
                    for (const auto& step : t.steps) pass(step.junction, at, left_out, skip);
                    pass(t.node, at, left_out, skip);
                    if (skip && left_out == missed) return;
                }
                const double total = cost + missed_place_cost * static_cast<double>(left_out - missed);
                states.push_back({t.node, t.forward, at, t.offset, total, parent, t.steps, left_out});
                open.push({total, states.size() - 1});
            };
            arrive(false);
            if (!places.empty()) arrive(true);
        }
    };
    std::size_t first = 0, first_missed = 0;
    if (!places.empty()) pass(from.node, first, first_missed, false);
    expand(from.node, from.forward, first, 0, from.forward ? start->length - from.offset : from.offset, -1);
    for (std::size_t guard = 0; !open.empty() && guard < 200000; ++guard) {
        const auto [cost, index] = open.top();
        open.pop();
        if (cost > best) break;
        if (!places.empty()) {
            // Not cheaper than one that passed as many places or more.
            const auto [it, fresh] = passed.try_emplace({states[index].node, states[index].forward}, states[index].k);
            if (!fresh && it->second >= states[index].k) continue;
            it->second = states[index].k;
        }
        const auto key = std::tuple{states[index].node, states[index].forward, states[index].k};
        if (const auto it = settled.find(key); it != settled.end() && it->second <= cost) continue;
        settled[key] = cost;
        const auto& state = states[index];
        const auto* info = network.node(state.node);
        if (!info) continue;
        if (state.node == target_node && (!places.empty() || state.k == through.size()) && rules.forward.value_or(state.forward) == state.forward) {
            const double along = state.forward ? target_offset - state.entry : state.entry - target_offset;
            const double total = cost + (std::max)(along, 0.0)
                               + (places.empty() ? 0.0 : missed_place_cost * static_cast<double>(places.size() - state.k));
            if (along >= -1e-6 && total < best) {
                best = total;
                best_state = static_cast<std::ptrdiff_t>(index);
            }
        }
        expand(state.node, state.forward, state.k, state.missed, cost + info->length,
               static_cast<std::ptrdiff_t>(index));
    }
    if (best_state == -2) return std::nullopt;

    Way way;
    way.cost = best;
    if (!places.empty()) {
        const auto* last = best_state >= 0 ? &states[static_cast<std::size_t>(best_state)] : nullptr;
        way.missed = last ? last->missed + places.size() - last->k : places.size() - first;
    }
    if (best_state == -1) {
        way.spans.push_back({from.node, from.forward, from.offset, target_offset, 0.0});
        way.arrival = {target_node, target_offset, from.forward};
        way.length = std::abs(target_offset - from.offset);
        return way;
    }
    std::vector<std::size_t> chain;
    for (auto at = best_state; at >= 0; at = states[static_cast<std::size_t>(at)].parent) {
        chain.push_back(static_cast<std::size_t>(at));
    }
    std::reverse(chain.begin(), chain.end());
    way.spans.push_back({from.node, from.forward, from.offset, from.forward ? start->length : 0.0, 0.0});
    double at = way.spans.back().length();
    for (std::size_t c = 0; c < chain.size(); ++c) {
        const auto& state = states[chain[c]];
        for (const auto& step : state.steps) way.junctions.push_back({step, at});
        const auto* info = network.node(state.node);
        const bool last = c + 1 == chain.size();
        const double to = last ? target_offset : (state.forward ? info->length : 0.0);
        way.spans.push_back({state.node, state.forward, state.entry, to, at});
        at += way.spans.back().length();
    }
    way.arrival = {target_node, target_offset, states[chain.back()].forward};
    way.length = at;
    return way;
}

// What the way from `from` costs (find_way's) to each of `points`, passed
// against its node (0) or along it (1); infinite: none. All of them share
// `branches` and `avoid`; the node of a point is entered though it is to be
// avoided, not run through.
using Arrivals = std::array<double, 2>;
std::vector<Arrivals> costs_to(const TrackNetwork& network, const TrackLocation& from, const std::vector<PlanPoint>& points,
                               const std::map<std::uint32_t, std::uint32_t>& branches, const std::set<std::uint32_t>& avoid) {
    constexpr double none = std::numeric_limits<double>::infinity();
    std::vector<Arrivals> costs(points.size(), {none, none});
    const auto* start = network.node(from.node);
    if (!start || start->kind != formats::TrackNodeKind::vector) return costs;
    std::multimap<std::uint32_t, std::size_t> on;
    for (std::size_t i = 0; i < points.size(); ++i) on.emplace(points[i].node, i);
    const auto arrive = [&](const std::uint32_t node, const bool forward, const double entry, const double cost) {
        for (auto [it, end] = on.equal_range(node); it != end; ++it) {
            const double along = forward ? points[it->second].offset - entry : entry - points[it->second].offset;
            if (along < -1e-6) continue;
            auto& best = costs[it->second][forward ? 1 : 0];
            best = (std::min)(best, cost + (std::max)(along, 0.0));
        }
    };
    arrive(from.node, from.forward, from.offset, 0.0);
    std::vector<double> reached(network.node_count() * 2, none);
    using Entry = std::pair<double, std::size_t>; // cost, node * 2 + forward
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> open;
    std::vector<Transition> out;
    const auto expand = [&](const std::uint32_t node, const bool forward, const double leave) {
        out.clear();
        transitions(network, node, forward ? 1 : 0, branches, out);
        for (const auto& t : out) {
            if (avoid.contains(t.node) && !on.contains(t.node)) continue;
            double cost = leave;
            for (const auto& step : t.steps) {
                const auto* state = step.facing ? network.junction(step.junction) : nullptr;
                if (state && !branches.contains(step.junction) && step.branch != state->main_route) cost += diverging_cost;
            }
            const auto key = static_cast<std::size_t>(t.node) * 2 + (t.forward ? 1 : 0);
            if (cost >= reached[key]) continue;
            reached[key] = cost;
            open.push({cost, key});
        }
    };
    expand(from.node, from.forward, from.forward ? start->length - from.offset : from.offset);
    while (!open.empty()) {
        const auto [cost, key] = open.top();
        open.pop();
        if (cost > reached[key]) continue;
        const auto node = static_cast<std::uint32_t>(key / 2);
        const bool forward = key % 2 == 1;
        const auto* info = network.node(node);
        if (!info) continue;
        arrive(node, forward, forward ? 0.0 : info->length, cost);
        if (!avoid.contains(node)) expand(node, forward, cost + info->length);
    }
    return costs;
}

[[nodiscard]] RouteMarkKind mark_kind(const PlanPointKind kind) {
    switch (kind) {
    case PlanPointKind::wait: return RouteMarkKind::wait;
    case PlanPointKind::reverse: return RouteMarkKind::reverse;
    case PlanPointKind::end: return RouteMarkKind::end;
    case PlanPointKind::via: break;
    }
    return RouteMarkKind::via;
}

[[nodiscard]] TrackPoint track_point(const formats::RoutePosition& position) {
    return {.tile_x = position.tile_x, .tile_z = position.tile_z, .x = position.x, .y = position.y, .z = position.z};
}

[[nodiscard]] formats::RoutePosition route_position(const TrackPoint& point) {
    return {.tile_x = point.tile_x, .tile_z = point.tile_z, .x = point.x, .y = point.y, .z = point.z};
}

} // namespace

double RouteLeg::length() const noexcept {
    return spans.empty() ? 0.0 : spans.back().start + spans.back().length();
}

std::optional<double> RouteLeg::locate(const std::uint32_t node, const double offset, const std::size_t hint,
                                       std::size_t* span) const {
    constexpr double tolerance = 0.5;
    const auto n = spans.size();
    for (std::size_t i = 0; i < n; ++i) {
        const auto k = (hint + i) % n;
        const auto& s = spans[k];
        if (s.node != node) continue;
        const double low = (std::min)(s.from, s.to);
        const double high = (std::max)(s.from, s.to);
        if (offset < low - tolerance || offset > high + tolerance) continue;
        if (span) *span = k;
        const double along = std::clamp(s.forward ? offset - s.from : s.from - offset, 0.0, s.length());
        return s.start + along;
    }
    return std::nullopt;
}

std::optional<TrackLocation> RouteLeg::at(double distance) const {
    if (spans.empty()) return std::nullopt;
    distance = std::clamp(distance, 0.0, length());
    for (const auto& s : spans) {
        if (distance > s.start + s.length() + 1e-9 && &s != &spans.back()) continue;
        const double along = std::clamp(distance - s.start, 0.0, s.length());
        return TrackLocation{s.node, s.forward ? s.from + along : s.from - along, s.forward};
    }
    return std::nullopt;
}

std::vector<RouteCrossing> route_crossings(const TrackNetwork& network, const TrainRoute& route, const TrackPoint& point,
                                           const double tolerance) {
    std::vector<RouteCrossing> found;
    for (std::size_t l = 0; l < route.legs.size(); ++l) {
        const auto& leg = route.legs[l];
        std::optional<RouteCrossing> best;
        for (const auto& span : leg.spans) {
            const double length = span.length();
            // Spans whose start is farther than their length and the
            // tolerance cannot come near it.
            const auto start = network.point(span.node, span.from);
            if (!start || distance(*start, point) > length + tolerance + 1.0) continue;
            for (double along = 0.0;; along += 1.0) {
                const double at = (std::min)(along, length);
                const double offset = span.forward ? span.from + at : span.from - at;
                if (const auto here = network.point(span.node, offset)) {
                    const double off = distance(*here, point);
                    if (off <= tolerance && (!best || off < best->off)) best = RouteCrossing{l, span.start + at, off};
                }
                if (at >= length) break;
            }
        }
        if (best) found.push_back(*best);
    }
    return found;
}

TrainRoute build_route(const TrackNetwork& network, const PathPlan& plan) {
    static std::atomic<std::uint64_t> count{0};
    TrainRoute route;
    route.made = ++count;
    route.name = plan.name;
    const auto* start = network.node(plan.start.node);
    if (!start || start->kind != formats::TrackNodeKind::vector) {
        route.error = "the start is not on a track";
        return route;
    }
    if (plan.points.empty()) {
        route.error = "the path has no end point";
        return route;
    }
    RouteLeg leg;
    double distance = 0.0;
    TrackLocation at = plan.start;
    for (std::size_t i = 0; i < plan.points.size(); ++i) {
        const auto& point = plan.points[i];
        const auto way = find_way(network, at, point.node, point.offset, point);
        route.places += point.places.size();
        if (way) route.missed += way->missed;
        if (!way) {
            route.error = "no way to point " + std::to_string(i + 1) + " (node " + std::to_string(point.node) + ")";
            return route;
        }
        for (const auto& span : way->spans) {
            auto shifted = span;
            shifted.start += distance;
            if (!leg.spans.empty()) {
                auto& last = leg.spans.back();
                if (last.node == shifted.node && last.forward == shifted.forward && std::abs(last.to - shifted.from) < 1e-6) {
                    last.to = shifted.to;
                    continue;
                }
            }
            if (shifted.length() < 1e-9 && !leg.spans.empty()) continue; // zero-length entries at node ends
            leg.spans.push_back(shifted);
        }
        for (const auto& [step, along] : way->junctions) {
            leg.junctions.push_back({step.junction, step.branch, step.facing, distance + along, i});
        }
        distance += way->length;
        leg.marks.push_back({mark_kind(point.kind), distance, point.wait, i});
        at = way->arrival;
        if (point.kind == PlanPointKind::end) break;
        if (point.kind == PlanPointKind::reverse && i + 1 < plan.points.size()) {
            route.legs.push_back(std::move(leg));
            leg = {};
            distance = 0.0;
            at.forward = !at.forward;
        }
    }
    if (!leg.spans.empty()) route.legs.push_back(std::move(leg));
    if (route.legs.empty()) route.error = "the path has no track";
    return route;
}

PathPlan order_points(const TrackNetwork& network, PathPlan plan) {
    if (plan.points.size() < 2 || plan.points.size() > most_ordered_points + 1 || plan.points.back().kind != PlanPointKind::end) return plan;
    const auto n = plan.points.size() - 1; // points to pass; the end is number n
    for (std::size_t i = 0; i <= n; ++i) {
        const auto& p = plan.points[i];
        if (!p.through.empty() || !p.places.empty() || (i < n && p.kind != PlanPointKind::via)) return plan;
    }
    const auto& branches = plan.points.back().branches;
    const auto& avoid = plan.points.back().avoid;
    const auto first = costs_to(network, plan.start, plan.points, branches, avoid);
    // From each point as it is passed: 2 * its number + 1 along its node.
    std::vector<std::vector<Arrivals>> next(n * 2);
    for (std::size_t s = 0; s < next.size(); ++s)
        next[s] = costs_to(network, {plan.points[s / 2].node, plan.points[s / 2].offset, s % 2 == 1}, plan.points, branches, avoid);
    constexpr double none = std::numeric_limits<double>::infinity();
    constexpr std::size_t nothing = std::numeric_limits<std::size_t>::max();
    struct Order {
        std::vector<std::size_t> passed; // the points as passed, in order; the end last
        double cost = none;
    };
    // The best way by the points already passed (a bit each) and the last of
    // them. `kept`: only in the order they are in.
    const auto search = [&](const bool kept) {
        const std::size_t sets = std::size_t{1} << n, states = n * 2;
        std::vector<double> cost(sets * states, none);
        std::vector<std::size_t> before(sets * states, nothing);
        Order way;
        std::size_t last = nothing;
        for (std::size_t set = 0; set < sets; ++set) {
            for (std::size_t s = 0; s < (set == 0 ? std::size_t{1} : states); ++s) {
                const double here = set == 0 ? 0.0 : cost[set * states + s];
                if (here == none) continue;
                const auto& onward = set == 0 ? first : next[s];
                for (std::size_t to = 0; to < n; ++to) {
                    if (set & (std::size_t{1} << to)) continue;
                    if (kept && set != (std::size_t{1} << to) - 1) continue;
                    for (std::size_t along = 0; along < 2; ++along) {
                        const auto slot = (set | (std::size_t{1} << to)) * states + to * 2 + along;
                        if (here + onward[to][along] >= cost[slot]) continue;
                        cost[slot] = here + onward[to][along];
                        before[slot] = set == 0 ? nothing : set * states + s;
                    }
                }
                if (set + 1 != sets) continue;
                for (std::size_t along = 0; along < 2; ++along) {
                    if (here + onward[n][along] >= way.cost) continue;
                    way.cost = here + onward[n][along];
                    way.passed = {n * 2 + along};
                    last = set * states + s;
                }
            }
        }
        for (; last != nothing; last = before[last]) way.passed.insert(way.passed.begin(), last % states);
        return way;
    };
    const auto marked = search(true), best = search(false);
    if (best.cost == none) return plan;
    std::vector<PlanPoint> points;
    for (const auto s : (marked.cost <= best.cost + 0.01 ? marked : best).passed) {
        points.push_back(plan.points[s / 2]);
        points.back().forward = s % 2 == 1;
    }
    plan.points = std::move(points);
    return plan;
}

std::vector<std::size_t> passing_numbers(const RouteLeg& leg, const std::vector<TrackLocation>& places) {
    std::vector<std::pair<double, std::size_t>> met;
    for (std::size_t i = 0; i < places.size(); ++i)
        met.emplace_back(leg.locate(places[i].node, places[i].offset).value_or(std::numeric_limits<double>::infinity()), i);
    std::ranges::sort(met);
    std::vector<std::size_t> numbers(places.size());
    for (std::size_t k = 0; k < met.size(); ++k) numbers[met[k].second] = k + 1;
    return numbers;
}

std::optional<std::uint32_t> junction_near(const TrackNetwork& network, const TrackPoint& point, const double tolerance) {
    std::optional<std::uint32_t> best;
    double best_distance = tolerance;
    for (std::uint32_t n = 1; n < network.node_count(); ++n) {
        const auto* node = network.node(n);
        if (!node || node->kind != formats::TrackNodeKind::junction) continue;
        const auto position = network.node_position(n);
        if (!position) continue;
        const double d = distance(*position, point);
        if (d <= best_distance) {
            best_distance = d;
            best = n;
        }
    }
    return best;
}

std::optional<PathPlan> plan_from_path(const TrackNetwork& network, const formats::TrainPath& path, std::string* error) {
    const auto fail = [&](std::string message) -> std::optional<PathPlan> {
        if (error) *error = std::move(message);
        return std::nullopt;
    };
    if (!path.ok()) return fail(path.error.empty() ? "empty path" : path.error);
    // The main line of nodes from the first one.
    std::vector<std::uint32_t> order;
    std::set<std::uint32_t> seen;
    for (std::uint32_t at = 0; at < path.nodes.size() && seen.insert(at).second; at = path.nodes[at].next) {
        order.push_back(at);
        if (path.nodes[at].next == formats::PathNode::invalid) break;
    }
    struct Resolved {
        bool junction = false;
        std::uint32_t node{};
        double offset{};
        TrackPoint place;
        const formats::PathNode* source = nullptr;
    };
    std::vector<Resolved> points;
    // Why the path as it is written does not fit the track.
    std::string misfit;
    for (const auto index : order) {
        const auto& source = path.nodes[index];
        const auto& pdp = path.points[source.point];
        Resolved resolved{.place = track_point(pdp.position), .source = &source};
        if (pdp.junction()) {
            auto junction = junction_near(network, resolved.place, 3.0);
            if (!junction) junction = junction_near(network, resolved.place, 8.0);
            if (!junction && misfit.empty()) misfit = "no junction at path point " + std::to_string(index);
            resolved.junction = true;
            resolved.node = junction.value_or(0);
        } else {
            const auto location = network.locate(resolved.place, 10.0);
            if (!location) return fail("no track at path point " + std::to_string(index));
            resolved.node = location->node;
            resolved.offset = location->offset;
        }
        points.push_back(resolved);
    }
    if (points.size() < 2) return fail("the path has fewer than two points");
    if (points.front().junction) return fail("the path starts at a junction");
    if (points.back().junction) return fail("the path ends at a junction");

    const auto mark = [&](PlanPoint& to, const std::size_t i) {
        to.node = points[i].node;
        to.offset = points[i].offset;
        if (i + 1 == points.size()) {
            to.kind = PlanPointKind::end;
        } else if (points[i].source->reverse()) {
            to.kind = PlanPointKind::reverse;
        } else if (points[i].source->wait()) {
            to.kind = PlanPointKind::wait;
            to.wait = static_cast<float>(points[i].source->wait_seconds());
        }
    };
    PathPlan plan;
    plan.name = path.name.empty() ? (path.id.empty() ? path.file : path.id) : path.name;
    plan.start = {points.front().node, points.front().offset, true};
    // The start direction: the one that reaches the first point, the shorter
    // way of the two (over places: the cheaper).
    const auto turn_out = [&](PathPlan& to, std::size_t* furthest) {
        std::optional<double> cost[2];
        for (const bool forward : {true, false}) {
            TrackLocation from = to.start;
            from.forward = forward;
            const auto& first = to.points.front();
            if (const auto way = find_way(network, from, first.node, first.offset, first, furthest))
                cost[forward] = first.places.empty() ? way->length : way->cost;
        }
        to.start.forward = cost[1] && (!cost[0] || *cost[1] <= *cost[0]);
        return cost[0] || cost[1];
    };

    // The branch towards the next point, as RTS picks it: the last branch
    // whose track reaches that point (0x4886EC keeps looking after a match,
    // so the highest index wins).
    const auto branch_to_next = [&](const std::size_t i) {
        std::optional<std::uint32_t> branch;
        const auto* junction = network.node(points[i].node);
        const auto& next = points[i + 1];
        for (std::uint32_t b = 0; junction && b + 1 < junction->pins.size(); ++b) {
            const auto* track = network.node(junction->pins[1 + b].node);
            if (!track || track->kind != formats::TrackNodeKind::vector) continue;
            bool reaches = !next.junction && track->index == next.node;
            if (next.junction) {
                for (const auto& far : track->pins) reaches = reaches || far.node == next.node;
            }
            if (reaches) branch = b;
        }
        return branch;
    };

    // As written: the junctions it lists, one after another.
    if (misfit.empty()) {
        std::vector<std::uint32_t> through;
        std::map<std::uint32_t, std::uint32_t> branches;
        for (std::size_t i = 1; i < points.size(); ++i) {
            const auto& point = points[i];
            if (point.junction) {
                through.push_back(point.node);
                if (const auto branch = branch_to_next(i)) branches[point.node] = *branch;
                continue;
            }
            PlanPoint plan_point;
            mark(plan_point, i);
            plan_point.through = std::move(through);
            plan_point.branches = std::move(branches);
            through.clear();
            branches.clear();
            plan.points.push_back(std::move(plan_point));
        }
        std::size_t furthest = 0;
        if (!turn_out(plan, &furthest)) {
            // The junctions of the first leg are the path's points from 1 on.
            misfit = "the path's first leg does not connect after its point " + std::to_string(furthest) + " of "
                   + std::to_string(plan.points.front().through.size() + 1);
        } else if (const auto route = build_route(network, plan); !route.ok()) {
            misfit = route.error;
        } else {
            return plan;
        }
    }

    // Made for another version of the route: junctions put in, moved or taken
    // out since, and one that does not fit loses the whole path. The places
    // of its points still lie on the line, so it is laid over those.
    plan.points.clear();
    std::vector<std::vector<std::uint32_t>> places;
    std::map<std::uint32_t, std::uint32_t> branches;
    std::size_t junctions = 0, lost = 0;
    double straight = 0.0;
    for (std::size_t i = 1; i < points.size(); ++i) {
        const auto& point = points[i];
        straight += distance(points[i - 1].place, point.place);
        const bool via = !point.junction && i + 1 < points.size() && !point.source->reverse() && !point.source->wait();
        if (point.junction || via) {
            std::vector<std::uint32_t> on;
            for (const auto& track : network.locate_all(point.place, place_tolerance)) on.push_back(track.node);
            if (point.junction && point.node != 0) {
                on.push_back(point.node);
                if (points[i + 1].node != 0)
                    if (const auto branch = branch_to_next(i)) branches[point.node] = *branch;
            }
            ++junctions;
            if (on.empty()) {
                ++lost;
            } else {
                places.push_back(std::move(on));
            }
            continue;
        }
        PlanPoint plan_point;
        mark(plan_point, i);
        plan_point.places = std::move(places);
        plan_point.branches = std::move(branches);
        places.clear();
        branches.clear();
        plan.points.push_back(std::move(plan_point));
    }
    if (!turn_out(plan, nullptr)) return fail(misfit);
    const auto route = build_route(network, plan);
    if (!route.ok()) return fail(misfit);
    double length = 0.0;
    for (const auto& leg : route.legs) length += leg.length();
    if ((lost + route.missed) * 4 > junctions || length > straight * 2.0 + 500.0)
        return fail(misfit + " (" + std::to_string(lost + route.missed) + " of its " + std::to_string(junctions)
                    + " places are off the way over the track there is)");
    return plan;
}

namespace {

// The nodes joined to `from` by their pins, the way they are run aside.
std::set<std::uint32_t> joined_nodes(const TrackNetwork& network, const std::uint32_t from) {
    std::set<std::uint32_t> seen{from};
    std::vector<std::uint32_t> open{from};
    while (!open.empty()) {
        const auto* node = network.node(open.back());
        open.pop_back();
        if (!node) continue;
        for (const auto& pin : node->pins)
            if (network.node(pin.node) && seen.insert(pin.node).second) open.push_back(pin.node);
    }
    return seen;
}

// The ends of a joined track (its end nodes' places).
std::vector<std::pair<std::uint32_t, TrackPoint>> ends_of(const TrackNetwork& network, const std::set<std::uint32_t>& nodes) {
    std::vector<std::pair<std::uint32_t, TrackPoint>> out;
    for (const auto n : nodes) {
        const auto* node = network.node(n);
        if (!node || node->kind != formats::TrackNodeKind::end) continue;
        if (const auto at = network.node_position(n)) out.emplace_back(n, *at);
    }
    return out;
}

// Every track a train comes to from a place, running the way it faces (or
// either way) and never turning back: how far it is (the track's near end)
// and the last junction before it.
struct Reached {
    double distance{};
    std::uint32_t junction{};
};
std::map<std::pair<std::uint32_t, bool>, Reached> reached_from(const TrackNetwork& network, const TrackLocation& from, const bool faces) {
    std::map<std::pair<std::uint32_t, bool>, Reached> out;
    using Entry = std::tuple<double, std::uint32_t, bool, std::uint32_t>; // distance, node, forward, junction
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> open;
    std::vector<Transition> ways;
    const auto expand = [&](const std::uint32_t node, const bool forward, const double leave) {
        ways.clear();
        transitions(network, node, forward ? 1 : 0, {}, ways);
        for (const auto& w : ways) open.push({leave, w.node, w.forward, w.steps.empty() ? 0u : w.steps.back().junction});
    };
    const auto* start = network.node(from.node);
    if (!start) return out;
    if (!faces || from.forward) expand(from.node, true, start->length - from.offset);
    if (!faces || !from.forward) expand(from.node, false, from.offset);
    while (!open.empty()) {
        const auto [distance, n, forward, junction] = open.top();
        open.pop();
        if (!out.emplace(std::pair{n, forward}, Reached{distance, junction}).second) continue;
        if (const auto* node = network.node(n)) expand(n, forward, distance + node->length);
    }
    return out;
}

} // namespace

RouteBreak find_break(const TrackNetwork& network, const TrackLocation& from, const TrackLocation& to, const bool faces) {
    RouteBreak out;
    const auto here = joined_nodes(network, from.node);
    if (!here.contains(to.node)) {
        out.kind = RouteBreak::Kind::gap;
        auto mine = ends_of(network, here), others = ends_of(network, joined_nodes(network, to.node));
        if (mine.empty())
            if (const auto at = network.point(from.node, from.offset)) mine.emplace_back(from.node, *at);
        if (others.empty())
            if (const auto at = network.point(to.node, to.offset)) others.emplace_back(to.node, *at);
        double best = std::numeric_limits<double>::infinity();
        for (const auto& [a, pa] : mine)
            for (const auto& [b, pb] : others)
                if (const double d = distance(pa, pb); d < best) {
                    best = d;
                    out.from = pa;
                    out.to = pb;
                    out.from_node = a;
                    out.to_node = b;
                }
        out.distance = std::isfinite(best) ? best : 0.0;
        return out;
    }
    // Joined: a track both come onto running the same way is one a train
    // from the first runs onto, stops and goes back from to the second.
    out.kind = RouteBreak::Kind::turns;
    const auto mine = reached_from(network, from, faces), others = reached_from(network, to, false);
    double best = std::numeric_limits<double>::infinity();
    for (const auto& [state, reached] : mine) {
        const auto other = others.find(state);
        if (other == others.end() || reached.junction == 0) continue;
        const double cost = reached.distance + other->second.distance;
        const auto* node = network.node(state.first);
        const auto at = network.node_position(reached.junction);
        if (!node || !at || cost >= best) continue;
        best = cost;
        out.kind = RouteBreak::Kind::turn;
        // Just past the switch (its end of the track it is joined by).
        const double in = (std::min)(node->length * 0.5, 1.0);
        out.turn = TrackLocation{state.first, state.second ? in : node->length - in, state.second};
        out.from = *at;
        out.from_node = reached.junction;
        out.to_node = state.first;
        if (const auto place = network.point(out.turn->node, out.turn->offset)) out.to = *place;
    }
    return out;
}

formats::TrainPath path_from_route(const TrackNetwork& network, const PathPlan& plan, const TrainRoute& route) {
    formats::TrainPath path;
    path.file = plan.name;
    path.id = plan.name;
    path.name = plan.name;
    const auto add = [&](const TrackPoint& where, const std::uint32_t kind, const std::uint32_t flags) {
        path.points.push_back({route_position(where), kind, 0});
        const auto index = static_cast<std::uint32_t>(path.nodes.size());
        if (!path.nodes.empty()) path.nodes.back().next = index;
        path.nodes.push_back({.flags = flags, .next = formats::PathNode::invalid, .next_siding = formats::PathNode::invalid,
                              .point = static_cast<std::uint32_t>(path.points.size() - 1)});
    };
    const auto add_on_leg = [&](const RouteLeg& leg, const double distance, const std::uint32_t flags) {
        const auto location = leg.at(distance);
        if (!location) return;
        if (const auto where = network.point(location->node, location->offset)) add(*where, 1, flags);
    };
    const auto start = network.point(plan.start.node, plan.start.offset);
    if (start) add(*start, 1, 0);
    // The game and RTS read the way a train faces at the start off the
    // straight line to the next point: one is put a little way on when that
    // line does not run the way the track does (a curve before the first
    // junction).
    if (start && !route.legs.empty()) {
        const auto& leg = route.legs.front();
        std::optional<TrackPoint> next;
        double next_distance = leg.length();
        if (!leg.marks.empty()) next_distance = leg.marks.front().distance;
        if (!leg.junctions.empty() && leg.junctions.front().distance <= next_distance) {
            next_distance = leg.junctions.front().distance;
            next = network.node_position(leg.junctions.front().junction);
        } else if (const auto location = leg.at(next_distance)) {
            next = network.point(location->node, location->offset);
        }
        if (next) {
            const double x = (next->tile_x - start->tile_x) * tile_size + next->x - start->x;
            const double z = (next->tile_z - start->tile_z) * tile_size + next->z - start->z;
            const double away = std::sqrt(x * x + z * z);
            const double ahead = (x * std::sin(start->heading) + z * std::cos(start->heading)) * (plan.start.forward ? 1.0 : -1.0);
            if (away > 1.0 && ahead < away * 0.5) add_on_leg(leg, (std::min)(20.0, next_distance * 0.5), 4);
        }
    }
    for (const auto& leg : route.legs) {
        // Junctions and marks in order of distance.
        struct Event {
            double distance{};
            bool junction = false;
            std::size_t index{};
        };
        std::vector<Event> events;
        for (std::size_t j = 0; j < leg.junctions.size(); ++j) events.push_back({leg.junctions[j].distance, true, j});
        for (std::size_t m = 0; m < leg.marks.size(); ++m) events.push_back({leg.marks[m].distance, false, m});
        std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) {
            return a.distance < b.distance || (a.distance == b.distance && a.junction && !b.junction);
        });
        for (std::size_t e = 0; e < events.size(); ++e) {
            const auto& event = events[e];
            if (!event.junction) {
                const auto& mark = leg.marks[event.index];
                std::uint32_t flags = 4;
                if (mark.kind == RouteMarkKind::reverse) flags = 1;
                if (mark.kind == RouteMarkKind::wait) flags = 2u | (static_cast<std::uint32_t>(mark.wait) << 16);
                if (mark.kind == RouteMarkKind::end) flags = 0;
                add_on_leg(leg, mark.distance, flags);
                continue;
            }
            const auto& pass = leg.junctions[event.index];
            if (const auto where = network.node_position(pass.junction)) add(*where, 2, 0);
            if (!pass.facing || e + 1 >= events.size()) continue;
            // RTS reads the branch from the next point (the last branch that
            // reaches it); add a point on the branch taken when that would
            // read differently.
            const auto& next = events[e + 1];
            const auto* junction = network.node(pass.junction);
            std::optional<std::uint32_t> read;
            const auto next_location = next.junction ? std::nullopt : leg.at(next.distance);
            for (std::uint32_t b = 0; junction && b + 1 < junction->pins.size(); ++b) {
                const auto* track = network.node(junction->pins[1 + b].node);
                if (!track || track->kind != formats::TrackNodeKind::vector) continue;
                bool reaches = false;
                if (next.junction) {
                    for (const auto& far : track->pins) reaches = reaches || far.node == leg.junctions[next.index].junction;
                } else {
                    reaches = next_location && next_location->node == track->index;
                }
                if (reaches) read = b;
            }
            if (read != pass.branch) {
                add_on_leg(leg, pass.distance + (std::min)(5.0, (next.distance - pass.distance) * 0.5), 4);
            }
        }
    }
    return path;
}

} // namespace openrts::simulation
