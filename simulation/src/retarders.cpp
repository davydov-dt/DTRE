// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/retarders.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <queue>
#include <tuple>

#include <openrts/simulation/track_network.hpp>

namespace openrts::simulation {
namespace {

// RTS puts a point within 2.5 m + 2.6 m of the track (0x4EDB4C, 0x47E364).
constexpr double place_tolerance = 5.1;
// How far along the track a point is looked for at most (m).
constexpr double reach_limit = 500.0;

// A point of the object's frame in the world, as RTS turns it (0x4EDB4C):
// X mirrored, then the ref's QDirection as written, then its position.
[[nodiscard]] TrackPoint place_point(const formats::RouteRetarder& r, const formats::RetarderPoint& p) {
    const double px = -p.x, py = p.y, pz = p.z;
    const double qx = r.rotation[0], qy = r.rotation[1], qz = r.rotation[2], qw = r.rotation[3];
    const double a = px * qw + pz * qy - py * qz;
    const double b = py * qw + px * qz + pz * qx;
    const double c = pz * qw - py * qx - px * qy;
    const double d = px * qx + py * qy + pz * qz;
    TrackPoint out;
    out.tile_x = r.position.tile_x;
    out.tile_z = r.position.tile_z;
    out.x = r.position.x + (qw * a - qx * d + qy * c - qz * b);
    out.y = r.position.y + (qw * b + qy * d + qz * a + qx * c);
    out.z = r.position.z + (qw * c + qz * d - qx * b - qy * a);
    return out;
}

// The vector nodes one comes onto through pin `pin` (a vector node's end
// pin, or a junction's), whichever way the junctions are set: from a
// junction's trunk onto every branch, from a branch onto the trunk. Each
// with whether it is entered at its start.
void arrivals(const TrackNetwork& network, const formats::TrackPin& pin, std::vector<std::pair<std::uint32_t, bool>>& out, int depth = 0) {
    const auto* target = network.node(pin.node);
    if (!target || depth > 16) return;
    switch (target->kind) {
    case formats::TrackNodeKind::vector:
        out.emplace_back(target->index, pin.direction == 1);
        return;
    case formats::TrackNodeKind::end:
        return;
    case formats::TrackNodeKind::junction:
        if (target->pins.size() < 2) return;
        if (pin.direction == 1) {
            for (std::size_t k = 1; k < target->pins.size(); ++k) arrivals(network, target->pins[k], out, depth + 1);
        } else {
            arrivals(network, target->pins[0], out, depth + 1);
        }
        return;
    }
}

} // namespace

std::unique_ptr<Retarders> Retarders::build(const formats::RouteRetarders& route, const TrackNetwork& network) {
    auto out = std::make_unique<Retarders>();
    for (const auto& r : route.retarders) {
        Retarder retarder{.id = r.id,
                          .name = r.name,
                          .shape = r.shape,
                          .sound = r.sound,
                          .position = r.position,
                          .min_force = r.min_force,
                          .max_force = r.max_force,
                          .first = out->points_.size(),
                          .count = r.points.size()};
        for (std::size_t i = 0; i < r.points.size(); ++i) {
            const auto& p = r.points[i];
            Point point{.retarder = r.id, .index = static_cast<std::uint32_t>(i), .at = place_point(r, p), .radius = p.radius, .decline = p.decline};
            if (const auto where = network.locate(point.at, place_tolerance)) {
                point.placed = true;
                point.node = where->node;
                point.offset = where->offset;
            }
            const float strongest = (std::max)(std::abs(r.min_force), std::abs(r.max_force));
            const double beyond = p.decline > 0.0f ? strongest / p.decline : 0.0;
            point.reach = static_cast<float>((std::min)(static_cast<double>((std::max)(p.radius, 0.0f)) + beyond, reach_limit));
            const float initial = i < r.initial.size() ? std::clamp(r.initial[i], 0.0f, 100.0f) : 0.0f;
            out->initial_.push_back(initial);
            point.setting = initial;
            out->points_.push_back(point);
        }
        out->retarders_.push_back(std::move(retarder));
    }
    for (std::size_t i = 0; i < out->points_.size(); ++i) {
        out->update_force(out->points_[i]);
        if (out->points_[i].placed) out->reach_from(i, network);
    }
    return out;
}

void Retarders::reach_from(const std::size_t index, const TrackNetwork& network) {
    const auto& p = points_[index];
    const auto* own = network.node(p.node);
    if (!own) return;
    const auto entry = [&](const std::uint32_t node, const double length) -> Reach& {
        auto& list = reach_[node];
        for (auto& r : list)
            if (r.point == index) return r;
        list.push_back(Reach{.point = index, .length = length});
        return list.back();
    };
    entry(p.node, own->length).own = p.offset;
    // Leaving a node at an end (0 its start, 1 its end), so far along: the
    // nearest first, each node's end once at its least.
    using Step = std::tuple<double, std::uint32_t, int>;
    std::priority_queue<Step, std::vector<Step>, std::greater<>> open;
    std::map<std::pair<std::uint32_t, int>, double> best;
    const auto leave = [&](const double d, const std::uint32_t node, const int end) {
        if (d > p.reach) return;
        const auto key = std::pair{node, end};
        if (const auto it = best.find(key); it != best.end() && it->second <= d) return;
        best[key] = d;
        open.emplace(d, node, end);
    };
    leave(p.offset, p.node, 0);
    leave(own->length - p.offset, p.node, 1);
    std::vector<std::pair<std::uint32_t, bool>> next;
    while (!open.empty()) {
        const auto [d, node, end] = open.top();
        open.pop();
        if (best[{node, end}] < d) continue;
        const auto* info = network.node(node);
        if (!info || info->pins.size() < 2) continue;
        next.clear();
        arrivals(network, info->pins[static_cast<std::size_t>(end)], next);
        for (const auto& [m, at_start] : next) {
            const auto* arrived = network.node(m);
            if (!arrived) continue;
            auto& r = entry(m, arrived->length);
            double& slot = at_start ? r.start : r.end;
            if (slot >= 0.0 && slot <= d) continue;
            slot = d;
            // On through it to its other end.
            leave(d + arrived->length, m, at_start ? 1 : 0);
        }
    }
}

void Retarders::update_force(Point& point) {
    const auto* r = retarder(point.retarder);
    const bool was = point.force > 0.0f;
    point.force = r ? (std::max)(0.0f, r->min_force + (r->max_force - r->min_force) * point.setting * 0.01f) : 0.0f;
    const bool now = point.force > 0.0f && point.placed;
    if (was && point.placed && !now) --active_;
    if (!was && now) ++active_;
}

std::size_t Retarders::unplaced() const noexcept {
    return static_cast<std::size_t>(std::count_if(points_.begin(), points_.end(), [](const auto& p) { return !p.placed; }));
}

const Retarders::Retarder* Retarders::retarder(const std::uint32_t id) const noexcept {
    for (const auto& r : retarders_)
        if (r.id == id) return &r;
    return nullptr;
}

const Retarders::Point* Retarders::point(const std::uint32_t retarder, const std::uint32_t index) const noexcept {
    const auto* r = this->retarder(retarder);
    if (!r || index >= r->count) return nullptr;
    return &points_[r->first + index];
}

bool Retarders::set(const std::uint32_t retarder, const std::uint32_t index, const float setting) {
    const auto* found = point(retarder, index);
    if (!found) return false;
    auto& p = points_[static_cast<std::size_t>(found - points_.data())];
    const float value = std::isfinite(setting) ? std::clamp(setting, 0.0f, 100.0f) : 0.0f;
    if (value == p.setting) return true;
    p.setting = value;
    update_force(p);
    ++revision_;
    return true;
}

void Retarders::reset() {
    for (std::size_t i = 0; i < points_.size(); ++i) set(points_[i].retarder, points_[i].index, initial_[i]);
}

float Retarders::initial(const std::uint32_t retarder, const std::uint32_t index) const noexcept {
    const auto* found = point(retarder, index);
    return found ? initial_[static_cast<std::size_t>(found - points_.data())] : 0.0f;
}

float Retarders::force_at_distance(const Point& point, const double distance) noexcept {
    if (point.force <= 0.0f) return 0.0f;
    if (distance <= point.radius) return point.force;
    if (point.decline <= 0.0f) return 0.0f;
    return (std::max)(0.0f, point.force - static_cast<float>(distance - point.radius) * point.decline);
}

std::optional<double> Retarders::distance(const std::size_t point, const std::uint32_t node, const double offset) const {
    const auto it = reach_.find(node);
    if (it == reach_.end()) return std::nullopt;
    for (const auto& r : it->second) {
        if (r.point != point) continue;
        double d = std::numeric_limits<double>::infinity();
        if (r.own >= 0.0) d = (std::min)(d, std::abs(offset - r.own));
        if (r.start >= 0.0) d = (std::min)(d, r.start + offset);
        if (r.end >= 0.0) d = (std::min)(d, r.end + (r.length - offset));
        if (std::isfinite(d)) return d;
    }
    return std::nullopt;
}

float Retarders::force_at(const std::uint32_t node, const double offset) const {
    if (active_ == 0) return 0.0f;
    const auto it = reach_.find(node);
    if (it == reach_.end()) return 0.0f;
    float force = 0.0f;
    for (const auto& r : it->second) {
        const auto& p = points_[r.point];
        if (p.force <= 0.0f) continue;
        double d = std::numeric_limits<double>::infinity();
        if (r.own >= 0.0) d = (std::min)(d, std::abs(offset - r.own));
        if (r.start >= 0.0) d = (std::min)(d, r.start + offset);
        if (r.end >= 0.0) d = (std::min)(d, r.end + (r.length - offset));
        if (std::isfinite(d)) force += force_at_distance(p, d);
    }
    return force;
}

RetarderLoad load_retarders(const core::Vfs& vfs, const core::VirtualPath& route, TrackNetwork& network) {
    RetarderLoad out;
    const auto found = formats::load_route_retarders(vfs, route);
    out.error = found.error;
    if (found.retarders.empty()) return out;
    auto retarders = Retarders::build(found, network);
    out.retarders = retarders->retarders().size();
    out.points = retarders->points().size();
    out.unplaced = retarders->unplaced();
    network.set_retarders(std::move(retarders));
    return out;
}

} // namespace openrts::simulation
