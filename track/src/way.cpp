// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/way.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <queue>

#include <glm/geometric.hpp>

namespace openrts::track {

namespace {

constexpr double pi = std::numbers::pi;
// Two paths meet where their ends are this near and face each other within
// some 3 degrees (a converted route's pieces lie a few centimetres apart).
constexpr double meet_within = 0.2, meet_turn = 0.9986;
constexpr double segment_length = 5.0; // m: the tracks' lines for what is beside them
constexpr double cell = 16.0;
constexpr double height_room = 3.0;

long long key(const long long x, const long long z) { return (x << 32) ^ static_cast<long long>(static_cast<std::uint32_t>(z)); }
long long cell_of(const double v, const double size) { return static_cast<long long>(std::floor(v / size)); }

TrackPose along(TrackPose pose, const bool reversed) {
    if (!reversed) return pose;
    pose.heading += pose.heading > 0.0 ? -pi : pi;
    pose.grade = -pose.grade;
    pose.curvature = -pose.curvature;
    return pose;
}

} // namespace

const TrackWayLeg& TrackWay::leg(const double s) const {
    auto it = std::upper_bound(legs.begin(), legs.end(), s, [](const double v, const TrackWayLeg& l) { return v < l.start; });
    return it == legs.begin() ? legs.front() : *(it - 1);
}

TrackSpot TrackWay::spot(const double s) const {
    if (legs.empty()) return {};
    const auto& l = leg(s);
    const double d = std::clamp(s - l.start, 0.0, l.length());
    return {l.track, l.path, l.reversed() ? l.from - d : l.from + d};
}

TrackPose TrackWay::pose(const double s) const {
    if (legs.empty()) return {};
    const auto& l = leg(s);
    return along(l.line.pose(spot(s).distance), l.reversed());
}

TrackPlaceFound TrackWay::place(const double s) const {
    const auto at = spot(s);
    TrackPlaceFound found{.track = at.track, .path = at.path, .distance = at.distance};
    if (!legs.empty()) found.pose = leg(s).line.pose(at.distance);
    return found;
}

std::optional<double> TrackWay::at(const TrackSpot& spot) const {
    for (const auto& l : legs) {
        if (l.track != spot.track || l.path != spot.path) continue;
        const double d = l.reversed() ? l.from - spot.distance : spot.distance - l.from;
        if (d >= -1e-3 && d <= l.length() + 1e-3) return l.start + std::clamp(d, 0.0, l.length());
    }
    return std::nullopt;
}

TrackWays::TrackWays(TrackPathIndex index) : index_(std::move(index)) {
    struct Place {
        glm::dvec3 at{0.0};
        glm::dvec2 out{0.0}; // the way out of the path there
    };
    const auto& entries = index_.entries;
    std::vector<Place> ends(entries.size() * 2);
    std::unordered_map<long long, std::vector<std::size_t>> near;
    for (std::size_t e = 0; e < entries.size(); ++e) {
        of_[entries[e].track].push_back(e);
        const auto& line = entries[e].line;
        for (const bool last : {false, true}) {
            const auto pose = line.pose(last ? line.length : 0.0);
            const double heading = pose.heading + (last ? 0.0 : pi);
            ends[e * 2 + last] = {pose.position, {std::sin(heading), std::cos(heading)}};
            near[key(cell_of(pose.position.x, 1.0), cell_of(pose.position.z, 1.0))].push_back(e * 2 + last);
        }
        const auto count = (std::max)(1, static_cast<int>(std::ceil(line.length / segment_length)));
        auto from = line.pose(0.0).position;
        for (int k = 1; k <= count; ++k) {
            const auto to = line.pose(line.length * k / count).position;
            const auto id = static_cast<std::uint32_t>(segments_.size());
            segments_.push_back({e, from, to});
            const auto x0 = cell_of((std::min)(from.x, to.x), cell), x1 = cell_of((std::max)(from.x, to.x), cell);
            const auto z0 = cell_of((std::min)(from.z, to.z), cell), z1 = cell_of((std::max)(from.z, to.z), cell);
            for (auto x = x0; x <= x1; ++x)
                for (auto z = z0; z <= z1; ++z) cells_[key(x, z)].push_back(id);
            from = to;
        }
    }
    joined_.resize(ends.size());
    for (std::size_t i = 0; i < ends.size(); ++i) {
        const auto& p = ends[i];
        const auto cx = cell_of(p.at.x, 1.0), cz = cell_of(p.at.z, 1.0);
        for (long long x = cx - 1; x <= cx + 1; ++x)
            for (long long z = cz - 1; z <= cz + 1; ++z) {
                const auto it = near.find(key(x, z));
                if (it == near.end()) continue;
                for (const auto j : it->second) {
                    if (j / 2 == i / 2) continue;
                    if (glm::length(ends[j].at - p.at) > meet_within || glm::dot(ends[j].out, p.out) > -meet_turn) continue;
                    joined_[i].push_back({j / 2, (j & 1) != 0});
                }
            }
        // As the scene has them, whatever the cells' order.
        std::sort(joined_[i].begin(), joined_[i].end(), [](const End& a, const End& b) { return std::pair(a.entry, a.last) < std::pair(b.entry, b.last); });
    }
}

std::optional<std::size_t> TrackWays::entry_of(const TrackSpot& spot) const {
    const auto it = of_.find(spot.track);
    if (it == of_.end()) return std::nullopt;
    for (const auto e : it->second)
        if (index_.entries[e].path == spot.path) return e;
    return std::nullopt;
}

std::optional<TrackWay> TrackWays::find(const TrackSpot& from, const TrackSpot& to, const double longest) const {
    const auto a = entry_of(from), b = entry_of(to);
    if (!a || !b) return std::nullopt;
    const auto& entries = index_.entries;
    const auto length = [&](const std::size_t e) { return entries[e].line.length; };
    // A state: an entry run through, `against` its path; its cost, the
    // metres to where it is entered (the first: from its other end, so what
    // lies behind the start is less than nothing).
    struct Reached {
        double cost = std::numeric_limits<double>::infinity();
        std::size_t before = static_cast<std::size_t>(-1);
        bool done = false;
    };
    std::map<std::size_t, Reached> reached; // by entry * 2 + against
    using Next = std::pair<double, std::size_t>;
    std::priority_queue<Next, std::vector<Next>, std::greater<>> open;
    const auto first_cost = [&](const bool against) { return against ? -(length(*a) - from.distance) : -from.distance; };
    double best = longest;
    std::optional<std::size_t> found;
    for (const bool against : {false, true}) {
        const auto state = *a * 2 + against;
        reached[state].cost = first_cost(against);
        open.emplace(first_cost(against), state);
    }
    while (!open.empty()) {
        const auto [cost, state] = open.top();
        open.pop();
        if (cost > best) break;
        auto& r = reached[state];
        if (r.done || cost > r.cost) continue;
        r.done = true;
        const auto e = state / 2;
        const bool against = (state & 1) != 0;
        if (e == *b) {
            const double total = cost + (against ? length(e) - to.distance : to.distance);
            if (total >= -1e-9 && total < best) {
                best = total;
                found = state;
            }
        }
        for (const auto& next : joined_[e * 2 + (against ? 0 : 1)]) {
            const auto to_state = next.entry * 2 + next.last; // entered at its last end: against it
            const double c = cost + length(e);
            auto& n = reached[to_state];
            if (n.done || c >= n.cost) continue;
            n.cost = c;
            n.before = state;
            open.emplace(c, to_state);
        }
    }
    if (!found) return std::nullopt;
    std::vector<std::size_t> states;
    for (auto s = *found; s != static_cast<std::size_t>(-1); s = reached[s].before) states.push_back(s);
    std::reverse(states.begin(), states.end());
    TrackWay way;
    for (std::size_t i = 0; i < states.size(); ++i) {
        const auto e = states[i] / 2;
        const bool against = (states[i] & 1) != 0;
        TrackWayLeg leg{.track = entries[e].track, .path = entries[e].path, .start = way.length, .line = entries[e].line};
        leg.from = i == 0 ? from.distance : against ? length(e) : 0.0;
        leg.to = i + 1 == states.size() ? to.distance : against ? 0.0 : length(e);
        if (leg.length() < 1e-6 && states.size() > 1) continue;
        way.length += leg.length();
        way.legs.push_back(std::move(leg));
    }
    if (way.legs.empty()) return std::nullopt;
    return way;
}

TrackWay TrackWays::on_from(const TrackSpot& from, const bool against, const double metres) const {
    TrackWay way;
    auto e = entry_of(from);
    bool back = against;
    double at = from.distance;
    std::map<std::size_t, bool> seen;
    while (e && way.length < metres) {
        if (!seen.emplace(*e * 2 + back, true).second) break;
        const auto& entry = index_.entries[*e];
        const double room = back ? at : entry.line.length - at;
        const double go = (std::min)(room, metres - way.length);
        if (go > 1e-6) {
            way.legs.push_back({.track = entry.track, .path = entry.path, .from = at, .to = back ? at - go : at + go, .start = way.length, .line = entry.line});
            way.length += go;
        }
        if (go < room) break;
        const auto& next = joined_[*e * 2 + (back ? 0 : 1)];
        if (next.empty()) break;
        // The straighter one: least curvature where it is entered.
        const auto straight = [&](const End& n) {
            const auto& line = index_.entries[n.entry].line;
            return std::abs(line.pose(n.last ? (std::max)(line.length - 5.0, 0.0) : (std::min)(5.0, line.length)).curvature);
        };
        const auto chosen = *std::min_element(next.begin(), next.end(), [&](const End& x, const End& y) { return straight(x) < straight(y) - 1e-9; });
        e = chosen.entry;
        back = chosen.last;
        at = back ? index_.entries[*e].line.length : 0.0;
    }
    return way;
}

std::vector<TrackWays::Beside> TrackWays::beside(const TrackPose& pose, const double reach) const {
    std::vector<Beside> out;
    const auto& p = pose.position;
    const glm::dvec2 right{std::cos(pose.heading), -std::sin(pose.heading)};
    std::map<std::size_t, std::pair<double, Beside>> nearest;
    const auto x0 = cell_of(p.x - reach, cell), x1 = cell_of(p.x + reach, cell), z0 = cell_of(p.z - reach, cell), z1 = cell_of(p.z + reach, cell);
    for (auto x = x0; x <= x1; ++x)
        for (auto z = z0; z <= z1; ++z) {
            const auto it = cells_.find(key(x, z));
            if (it == cells_.end()) continue;
            for (const auto id : it->second) {
                const auto& s = segments_[id];
                const glm::dvec2 a{s.a.x - p.x, s.a.z - p.z}, d{s.b.x - s.a.x, s.b.z - s.a.z};
                const double length2 = glm::dot(d, d);
                const double t = length2 > 0.0 ? std::clamp(-glm::dot(a, d) / length2, 0.0, 1.0) : 0.0;
                const auto q = a + d * t;
                const double away = glm::length(q);
                const auto at = s.a + (s.b - s.a) * t;
                if (away > reach || std::abs(at.y - p.y) > height_room) continue;
                const auto known = nearest.find(s.entry);
                if (known != nearest.end() && known->second.first <= away) continue;
                nearest[s.entry] = {away, {s.entry, glm::dot(q, right), at}};
            }
        }
    for (const auto& [_, b] : nearest) out.push_back(b.second);
    return out;
}

} // namespace openrts::track
