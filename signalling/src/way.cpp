// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A way on the game's track as the interlocking's steps (include/openrts/signalling/way.hpp).

#include <openrts/signalling/way.hpp>

#include <algorithm>

namespace openrts::signalling {

namespace {
// An edge the way only touches at an end is not under it.
constexpr double touch_m = 0.01;
// A way that ends (begins) at a signal lies within this of the signal's joint: signals this close
// stand at one joint (RouteBuildOptions::joint_m), and the place given is the signal's own.
constexpr double at_joint_m = 3.5;

bool starts_routes(const Infrastructure& in, const SignalId id) {
    if (id == SignalId::none) return false;
    const auto& s = in.at(id);
    return s.station != StationId::none && s.kind != SignalKind::block && !s.als_only;
}
} // namespace

Way way_over(const Infrastructure& in, const RouteBinding& binding, const std::span<const WaySpan> spans, const RouteKind kind,
             const bool from_signal, const std::span<const RouteId> standing) {
    Way w;
    std::vector<double> cover; // metres of each edge under the way
    double start_into = 0.0;   // how far into its first edge the way begins
    for (const auto& s : spans) {
        const auto it = binding.pieces.find(s.node);
        if (it == binding.pieces.end()) continue;
        const bool up = s.to >= s.from;
        const double lo = std::min(s.from, s.to), hi = std::max(s.from, s.to);
        const auto take = [&](const RouteBinding::Span& p) {
            const double part = std::min(hi, p.to) - std::max(lo, p.from);
            if (part <= touch_m || p.edge >= in.edges.size()) return;
            if (!w.edges.empty() && w.edges.back() == p.edge) {
                cover.back() += part;
                return;
            }
            if (w.edges.empty()) start_into = up ? std::max(0.0, lo - p.from) : std::max(0.0, p.to - hi);
            w.edges.push_back(p.edge);
            w.dirs.push_back(p.forward == up ? std::int8_t{+1} : std::int8_t{-1});
            cover.push_back(part);
        };
        if (up) {
            for (const auto& p : it->second) take(p);
        } else {
            for (auto p = it->second.rbegin(); p != it->second.rend(); ++p) take(*p);
        }
    }
    // Its end at a signal, a little past the signal's joint: the edge beyond is not the way's.
    if (w.edges.size() > 1 && cover.back() <= at_joint_m) {
        w.edges.pop_back();
        w.dirs.pop_back();
        cover.pop_back();
    }
    const auto n = w.edges.size();
    if (n == 0) return w;
    const auto near_node = [&](const std::size_t i) { return w.dirs[i] > 0 ? in.edges[w.edges[i]].a : in.edges[w.edges[i]].b; };
    const auto far_node = [&](const std::size_t i) { return w.dirs[i] > 0 ? in.edges[w.edges[i]].b : in.edges[w.edges[i]].a; };
    for (std::size_t i = 0; i + 1 < n; ++i)
        if (far_node(i) != near_node(i + 1)) {
            w.broken = true;
            return w;
        }
    // The route from `sig` that lies along the way from edge `first` on: the whole of one (the longest),
    // else the first whose beginning the way's end lies in. How many of the way's edges it takes.
    const auto route_from = [&](const SignalId sig, const std::size_t first, std::size_t& taken) {
        RouteId whole = RouteId::none, part = RouteId::none;
        std::size_t whole_len = 0, part_len = 0;
        for (const auto id : in.routes_from(sig)) {
            const auto& r = in.at(id);
            if (r.kind != kind || r.beyond_entry || r.path.empty()) continue;
            std::size_t k = 0;
            while (k < r.path.size() && first + k < n && r.path[k] == w.edges[first + k]) ++k;
            if (k == r.path.size()) {
                if (k > whole_len) {
                    whole = id;
                    whole_len = k;
                }
            } else if (first + k == n && k > 0 && part == RouteId::none) {
                part = id;
                part_len = k;
            }
        }
        taken = whole != RouteId::none ? whole_len : part_len;
        return whole != RouteId::none ? whole : part;
    };
    std::size_t inside = 0; // the joints before this one lie in a route taken already
    // A train past the signal of a route set for it: the rest of that route.
    if (!from_signal) {
        std::size_t longest = 0;
        for (const auto id : standing) {
            const auto& r = in.at(id);
            const auto at = static_cast<std::size_t>(std::find(r.path.begin(), r.path.end(), w.edges[0]) - r.path.begin());
            if (r.dir_at(at) != w.dirs[0]) continue;
            std::size_t k = 0;
            while (at + k < r.path.size() && k < n && r.path[at + k] == w.edges[k]) ++k;
            if (k <= longest || (at + k < r.path.size() && k < n)) continue; // the way leaves it
            w.under = id;
            longest = k;
        }
        if (w.under != RouteId::none) {
            w.steps.push_back({w.under, SwitchId::none, false});
            inside = longest - 1;
        }
    }
    // A way from a signal that begins just past the signal's joint.
    if (from_signal && start_into <= at_joint_m && !(n > 1 && cover.front() <= at_joint_m)) {
        if (const auto sig = in.signal_at(near_node(0), w.dirs[0]); starts_routes(in, sig)) {
            std::size_t taken = 0;
            const auto route = route_from(sig, 0, taken);
            if (route == RouteId::none) {
                w.no_route = sig;
                return w;
            }
            w.steps.push_back({route, SwitchId::none, false});
            inside = taken - 1;
        }
    }
    for (std::size_t i = 0; i + 1 < n; ++i) {
        if (i < inside) continue;
        const auto node = far_node(i);
        if (const auto sig = in.signal_at(node, w.dirs[i + 1]); starts_routes(in, sig)) {
            std::size_t taken = 0;
            const auto route = route_from(sig, i + 1, taken);
            if (route == RouteId::none) {
                w.no_route = sig;
                return w;
            }
            w.steps.push_back({route, SwitchId::none, false});
            inside = i + taken;
            continue;
        }
        if (const auto id = in.nodes[node].sw; id != SwitchId::none) {
            const auto& sw = in.at(id);
            const auto a = w.edges[i], b = w.edges[i + 1];
            if (a == sw.minus || b == sw.minus) w.steps.push_back({RouteId::none, id, true});
            else if (a == sw.plus || b == sw.plus) w.steps.push_back({RouteId::none, id, false});
        }
    }
    return w;
}

std::vector<RouteId> standing_over(const Infrastructure& in, const Way& way, const std::span<const RouteId> standing) {
    std::vector<RouteId> out;
    const auto n = way.edges.size();
    if (way.broken || n == 0) return out;
    const auto near_node = [&](const std::size_t i) { return way.dirs[i] > 0 ? in.edges[way.edges[i]].a : in.edges[way.edges[i]].b; };
    for (std::size_t i = 0; i < n;) {
        // The route that goes farthest along the way from here: from its beginning, but the way's own
        // beginning may lie inside it (a point of the route database past the signal's joint).
        RouteId best = RouteId::none;
        std::size_t length = 0;
        for (const auto id : standing) {
            const auto& r = in.at(id);
            const auto at = static_cast<std::size_t>(std::find(r.path.begin(), r.path.end(), way.edges[i]) - r.path.begin());
            if (at == r.path.size() || r.dir_at(at) != way.dirs[i] || (at != 0 && i != 0)) continue;
            std::size_t k = 0;
            while (at + k < r.path.size() && i + k < n && r.path[at + k] == way.edges[i + k]) ++k;
            if (at + k < r.path.size() && i + k < n) continue; // the way leaves it
            if (k > length) {
                best = id;
                length = k;
            }
        }
        if (best != RouteId::none) {
            // Joined at a switch, not at a signal: what is before that switch is not set.
            if (i != 0 && in.nodes[near_node(i)].sw != SwitchId::none) return {};
            out.push_back(best);
            i += length;
            continue;
        }
        if (i != 0 && (in.nodes[near_node(i)].sw != SwitchId::none || starts_routes(in, in.signal_at(near_node(i), way.dirs[i])))) return {};
        ++i;
    }
    return out;
}

} // namespace openrts::signalling
