// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "fill_row.hpp"

#include <openrts/scene/prefab.hpp>
#include <openrts/track/chainage.hpp>
#include <openrts/ui/text.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>

namespace openrts::editor {

using ui::tr;

namespace {

constexpr double pi = 3.14159265358979323846;
constexpr double degrees = pi / 180.0;
// A run's samples this far apart, and how far a step over a joint goes.
constexpr double run_every = 1.0;
constexpr double across = 0.01;
// A mitred corner is not pushed out farther than this many offsets.
constexpr double most_mitre = 4.0;

[[nodiscard]] double wrapped(double angle) noexcept {
    angle = std::fmod(angle, 2.0 * pi);
    if (angle > pi) angle -= 2.0 * pi;
    if (angle <= -pi) angle += 2.0 * pi;
    return angle;
}

// The unit vector to the right of a heading, in (x, z).
[[nodiscard]] RoutePoint right_of(const double heading) noexcept {
    return {std::cos(heading), -std::sin(heading)};
}

// The sides a row stands on: +1 the right, -1 the left.
[[nodiscard]] std::vector<double> sides_of(const RowSettings& settings, const double offset) {
    // Both sides of a run with no offset are one place.
    if (settings.side == RowSide::both && offset >= 0.01) return {1.0, -1.0};
    return {settings.side == RowSide::left ? -1.0 : 1.0};
}

// The way an object of the row looks: along the run (the left side's
// turned round), or all one way.
[[nodiscard]] double yaw_of(const RowSettings& settings, const double heading, const double side) noexcept {
    const double turn = settings.turn * degrees;
    return wrapped(settings.follow ? heading + (side < 0.0 ? pi : 0.0) + turn : turn);
}

} // namespace

TrackRun::Sample TrackRun::at(const double s) const {
    if (samples.empty()) return {};
    if (s <= samples.front().s) return samples.front();
    if (s >= samples.back().s) return samples.back();
    const auto next = std::upper_bound(samples.begin(), samples.end(), s, [](const double value, const Sample& sample) { return value < sample.s; });
    const auto& b = *next;
    const auto& a = *(next - 1);
    const double t = b.s > a.s ? (s - a.s) / (b.s - a.s) : 0.0;
    Sample out = t < 0.5 ? a : b;
    out.position = a.position + (b.position - a.position) * t;
    out.heading = a.heading + wrapped(b.heading - a.heading) * t;
    out.s = s;
    return out;
}

TrackRun::Place TrackRun::place(const double s) const {
    if (samples.empty()) return {};
    auto next = std::upper_bound(samples.begin(), samples.end(), s, [](const double value, const Sample& sample) { return value < sample.s; });
    const auto& before = next == samples.begin() ? samples.front() : *(next - 1);
    const double on = (std::max)(0.0, std::clamp(s, samples.front().s, samples.back().s) - before.s);
    Place out{before.spot, before.reversed};
    out.spot.distance = (std::max)(0.0, before.spot.distance + (before.reversed ? -on : on));
    return out;
}

std::optional<std::pair<double, double>> TrackRun::nearest(const RoutePoint& point) const {
    if (samples.empty()) return std::nullopt;
    std::size_t best = 0;
    double least = 1e300;
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const double dx = samples[i].position.x - point.x, dz = samples[i].position.z - point.z;
        if (const double d = dx * dx + dz * dz; d < least) {
            least = d;
            best = i;
        }
    }
    // Between it and its neighbours: the nearest place of the two legs.
    double s = samples[best].s, distance = std::sqrt(least);
    for (const std::size_t from : {best > 0 ? best - 1 : best, best}) {
        if (from + 1 >= samples.size()) continue;
        const auto& a = samples[from];
        const auto& b = samples[from + 1];
        const double dx = b.position.x - a.position.x, dz = b.position.z - a.position.z;
        const double length2 = dx * dx + dz * dz;
        if (!(length2 > 0.0)) continue;
        const double t = std::clamp(((point.x - a.position.x) * dx + (point.z - a.position.z) * dz) / length2, 0.0, 1.0);
        const double d = std::hypot(point.x - (a.position.x + dx * t), point.z - (a.position.z + dz * t));
        if (d < distance) {
            distance = d;
            s = a.s + (b.s - a.s) * t;
        }
    }
    return std::pair{s, distance};
}

TrackRun track_run(const scene::Scene& track_scene, const track::PieceSource& pieces, const track::TrackSpot& start, const double reach) {
    // One way from the start: a place at every whole metre of it, piece by
    // piece (a piece's path is a line; over its end, the track's walk).
    const auto walk = [&](const bool against, std::vector<TrackRun::Sample>& out) {
        auto spot = start;
        bool reversed = against;
        double s = 0.0; // walked to the spot
        std::set<std::tuple<scene::ObjectId, std::uint32_t, bool>> seen;
        while (s < reach) {
            const auto* object = track_scene.find(spot.track);
            const auto line = object ? track::track_path(*object, spot.path, pieces) : std::nullopt;
            if (!line || !line->pose || !(line->length > 0.0)) break;
            if (!seen.insert({spot.track, spot.path, reversed}).second) break; // round a loop
            spot.distance = std::clamp(spot.distance, 0.0, line->length);
            const double room = reversed ? spot.distance : line->length - spot.distance;
            // The way the metres grow against the path's own.
            const bool back = reversed != against;
            const auto add = [&](const double d) {
                const double on = std::clamp(spot.distance + (reversed ? -d : d), 0.0, line->length);
                const auto pose = line->pose(on);
                out.push_back({pose.position,
                               wrapped(pose.heading + (back ? pi : 0.0)),
                               against ? -(s + d) : s + d,
                               back ? -pose.grade : pose.grade,
                               pose.cant,
                               back ? -pose.curvature : pose.curvature,
                               {spot.track, spot.path, on},
                               back});
            };
            double last = -1.0;
            for (double d = (std::max)(0.0, std::ceil(s / run_every - 1e-9) * run_every - s); d <= room + 1e-9 && s + d <= reach + 1e-9; d += run_every) {
                if (against && s + d < run_every * 0.5) continue; // the start itself: the other way's
                add(d);
                last = d;
            }
            // The path's end too (a joint, the track's end).
            if (room - last > 1e-6 && s + room <= reach + 1e-9 && !(against && s + room < run_every * 0.5)) add(room);
            const auto next = track::walk_track(track_scene, pieces, spot, reversed, room + across);
            if (next.walked < room + across - 1e-6) break; // the track's end
            s += room + across;
            spot = next.spot;
            reversed = next.reversed;
        }
    };
    std::vector<TrackRun::Sample> back, forth;
    walk(true, back);
    walk(false, forth);
    TrackRun run;
    run.samples.assign(back.rbegin(), back.rend());
    run.samples.insert(run.samples.end(), forth.begin(), forth.end());
    return run;
}

RowPlan row_along_track(const TrackRun& run, const double from, const double to, const RowSettings& settings, const RowGround& ground) {
    RowPlan plan;
    if (run.empty()) {
        plan.error = tr("There is no track there.");
        return plan;
    }
    const double a = std::clamp(from, run.first(), run.last()), b = std::clamp(to, run.first(), run.last());
    plan.length = std::abs(b - a);
    const double way = b >= a ? 1.0 : -1.0;
    // The run for the picture: a point every few metres of a long one.
    const double every = (std::max)(run_every, plan.length / 1500.0);
    for (double s = 0.0; s < plan.length; s += every) plan.line.push_back(run.at(a + way * s).position);
    plan.line.push_back(run.at(b).position);

    const double step = std::clamp(settings.step, row_least_step, row_most_step);
    const double offset = std::clamp(settings.offset(), 0.0, row_most_offset);
    const auto sides = sides_of(settings, offset);
    const auto count = static_cast<std::size_t>(std::floor(plan.length / step + 1e-6)) + 1;
    for (std::size_t k = 0; k < count; ++k) {
        const auto sample = run.at(a + way * static_cast<double>(k) * step);
        const double heading = way > 0.0 ? sample.heading : sample.heading + pi;
        const auto right = right_of(heading);
        for (const double side : sides) {
            if (plan.spots.size() >= row_most_objects) {
                plan.full = true;
                return plan;
            }
            const RoutePoint at{sample.position.x + right.x * side * offset, sample.position.z + right.z * side * offset};
            const auto height = ground ? ground(at) : std::nullopt;
            plan.spots.push_back({at, height.value_or(sample.position.y), yaw_of(settings, heading, side)});
        }
    }
    return plan;
}

RowPlan row_along_line(const std::span<const glm::dvec3> points, const RowSettings& settings, const RowGround& ground) {
    RowPlan plan;
    // Its corners: the points apart in plan.
    for (const auto& point : points)
        if (plan.line.empty() || std::hypot(point.x - plan.line.back().x, point.z - plan.line.back().z) > 1e-3) plan.line.push_back(point);
    const auto& p = plan.line;
    if (p.size() < 2) {
        plan.error = tr("A line needs two points.");
        return plan;
    }
    std::vector<double> headings; // each leg's
    for (std::size_t i = 0; i + 1 < p.size(); ++i) {
        headings.push_back(std::atan2(p[i + 1].x - p[i].x, p[i + 1].z - p[i].z));
        plan.length += std::hypot(p[i + 1].x - p[i].x, p[i + 1].z - p[i].z);
    }
    const double step = std::clamp(settings.step, row_least_step, row_most_step);
    const double offset = std::clamp(settings.offset(), 0.0, row_most_offset);
    for (const double side : sides_of(settings, offset)) {
        // The line aside of it: each corner along the bisector of its legs.
        std::vector<RoutePoint> q;
        for (std::size_t i = 0; i < p.size(); ++i) {
            const auto in = right_of(headings[i > 0 ? i - 1 : 0]), out = right_of(headings[(std::min)(i, headings.size() - 1)]);
            RoutePoint normal{in.x + out.x, in.z + out.z};
            const double length = std::hypot(normal.x, normal.z);
            double reach = 1.0;
            if (length > 1e-6) {
                normal = {normal.x / length, normal.z / length};
                reach = (std::min)(most_mitre, 1.0 / (std::max)(1e-6, normal.x * in.x + normal.z * in.z));
            } else {
                normal = in; // a leg straight back
            }
            q.push_back({p[i].x + normal.x * side * offset * reach, p[i].z + normal.z * side * offset * reach});
        }
        double next = 0.0; // from the leg's start to the next object
        for (std::size_t i = 0; i + 1 < q.size(); ++i) {
            const double dx = q[i + 1].x - q[i].x, dz = q[i + 1].z - q[i].z;
            const double length = std::hypot(dx, dz);
            if (!(length > 1e-6)) continue;
            for (; next <= length + 1e-6; next += step) {
                if (plan.spots.size() >= row_most_objects) {
                    plan.full = true;
                    return plan;
                }
                const double t = (std::min)(1.0, next / length);
                const RoutePoint at{q[i].x + dx * t, q[i].z + dz * t};
                const auto height = ground ? ground(at) : std::nullopt;
                plan.spots.push_back({at, height.value_or(p[i].y + (p[i + 1].y - p[i].y) * t), yaw_of(settings, headings[i], side)});
            }
            next -= length;
        }
    }
    return plan;
}

std::vector<ObjectKey> place_row(World& world, const RowPlan& plan, const RowSettings& settings, const std::string& name, std::string& error) {
    std::vector<ObjectKey> made;
    if (!world.active()) {
        error = tr("the live world is off: open the project whose built route the game shows");
        return made;
    }
    if (world.stepping()) {
        error = tr("a gesture is under way in the editor: try again");
        return made;
    }
    if (settings.model.empty()) {
        error = tr("The row has no model.");
        return made;
    }
    if (plan.spots.empty()) {
        error = plan.error.empty() ? std::string(tr("Nothing to place.")) : plan.error;
        return made;
    }
    made.reserve(plan.spots.size());
    // Named as an object dropped from the Assets window: by its model's file.
    const auto slash = settings.model.find_last_of("/\\");
    const std::string label = slash == std::string::npos ? settings.model : settings.model.substr(slash + 1);
    const bool prefab = scene::prefab_file(settings.model);
    for (const auto& spot : plan.spots) {
        const auto place = route_position(spot.at, spot.y);
        RoutePose pose;
        pose.tile_x = place.tile_x;
        pose.tile_z = place.tile_z;
        pose.position = {place.x, place.y, place.z};
        pose.rotation = glm::angleAxis(static_cast<float>(spot.yaw), glm::vec3{0.0f, 1.0f, 0.0f});
        const auto key = prefab ? world.create_prefab_copy(settings.model, pose, {}, error, false) : world.create_model(settings.model, pose, label, error, false);
        if (!key) {
            world.cancel();
            made.clear();
            return made;
        }
        made.push_back(*key);
    }
    world.commit(name);
    if (error = world.take_refusal(); !error.empty()) {
        made.clear();
        return made;
    }
    // Those that went to another scene when the step ended.
    for (auto& key : made)
        if (const auto it = world.moved().find(key); it != world.moved().end()) key = it->second;
    world.choose(made);
    return made;
}

} // namespace openrts::editor
