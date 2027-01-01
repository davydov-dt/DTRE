// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/platform_body.hpp>

#include "structure_builder.hpp"

#include <openrts/track/catenary.hpp>
#include <openrts/track/chainage.hpp>
#include <openrts/track/items.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

#include <glm/geometric.hpp>

namespace openrts::track {

namespace {

constexpr double pi = std::numbers::pi;
constexpr double track_bed = platform_ground - catenary_rail_top; // m the ground lies under a track's base
constexpr double sample_step = 1.0;  // m along the track
constexpr double past_ends = 24.0;   // m looked at past the ends: the longest ramp, the curves' lead
constexpr double lead = 10.0;        // m the widening for a curve begins before it, and grows over
constexpr double side_fall = 0.01;   // rise per metre: the water runs away from the track, off an island to both
constexpr double beside_least = 2.5; // m from the axis: nearer it is a switch's other way, not a track beside
constexpr double beside_step = 4.0;  // m along the tracks beside
constexpr double width_grows = 0.2;  // m a metre, where an island's other track changes
constexpr double least_shown = 0.5;  // m: no narrower, whatever the tracks

glm::dvec2 plan_of(const glm::dvec3& p) { return {p.x, p.z}; }

TrackPose turned(TrackPose pose) {
    pose.heading += pose.heading > 0.0 ? -pi : pi;
    pose.grade = -pose.grade;
    pose.curvature = -pose.curvature;
    return pose;
}

// The poses along the way the trains go from a spot, each `step` m, no more
// than `count` + 1; where the track ends the rest is missing.
struct Run {
    std::vector<TrackPose> poses;
    std::vector<PlatformLine::Under> under;
};
Run run_along(const scene::Scene& scene, const PieceSource& pieces, const TrackSpot& spot, const bool reversed, const std::size_t count, const double step) {
    Run out;
    TrackWalked at{spot, reversed, 0.0};
    double done = 0.0;
    for (int guard = 0; guard < 100000 && out.poses.size() <= count; ++guard) {
        const auto* object = scene.find(at.spot.track);
        const auto line = object ? track_path(*object, at.spot.path, pieces) : std::nullopt;
        if (!line || !line->pose) break;
        const double from = std::clamp(at.spot.distance, 0.0, line->length);
        const double room = at.reversed ? from : line->length - from;
        while (out.poses.size() <= count) {
            const double s = static_cast<double>(out.poses.size()) * step - done;
            if (s > room + 1e-6) break;
            const auto pose = line->pose(std::clamp(at.reversed ? from - s : from + s, 0.0, line->length));
            out.poses.push_back(at.reversed ? turned(pose) : pose);
        }
        if (room > 1e-2) out.under.push_back({at.spot.track, at.spot.path, done, done + room});
        if (out.poses.size() > count) break;
        constexpr double over = 0.001; // m onto the next object
        const auto next = walk_track(scene, pieces, at.spot, at.reversed, room + over);
        if (next.walked < room + over * 0.5) break;
        done += room + over;
        at = next;
    }
    return out;
}

// The most within `reach` samples each side, then their mean over as many.
std::vector<double> led_in(const std::vector<double>& of, const std::size_t reach) {
    const auto n = of.size();
    std::vector<double> most(n), out(n);
    const auto around = [&](const std::size_t i) { return std::pair{i > reach ? i - reach : 0, (std::min)(i + reach, n - 1)}; };
    for (std::size_t i = 0; i < n; ++i) {
        const auto [a, b] = around(i);
        most[i] = *std::max_element(of.begin() + static_cast<std::ptrdiff_t>(a), of.begin() + static_cast<std::ptrdiff_t>(b) + 1);
    }
    std::vector<double> sum(n + 1, 0.0);
    for (std::size_t i = 0; i < n; ++i) sum[i + 1] = sum[i] + most[i];
    for (std::size_t i = 0; i < n; ++i) {
        const auto [a, b] = around(i);
        out[i] = (sum[b + 1] - sum[a]) / static_cast<double>(b + 1 - a);
    }
    return out;
}

double angle_mix(const double a, const double b, const double t) { return a + std::remainder(b - a, 2.0 * pi) * t; }
template <typename T> T between(const T& a, const T& b, const double t) { return static_cast<T>(a + (b - a) * t); }
TrackPose pose_between(const TrackPose& a, const TrackPose& b, const double t) {
    TrackPose out = a;
    out.position = between(a.position, b.position, t);
    out.heading = angle_mix(a.heading, b.heading, t);
    out.grade = between(a.grade, b.grade, t);
    out.cant = between(a.cant, b.cant, t);
    out.curvature = between(a.curvature, b.curvature, t);
    return out;
}

} // namespace

// ---- Descriptions ------------------------------------------------------------

void describe(reflect::Type<PlatformThing>& type) {
    type.name("PlatformThing");
    type.field("model", &PlatformThing::model, {.label = "Model", .asset = "model"});
    type.field("step", &PlatformThing::step, {.label = "Every", .unit = "m", .min = 0.5, .max = 1000.0});
    type.field("first", &PlatformThing::first, {.label = "The first one at", .unit = "m", .min = 0.0});
    type.field("back", &PlatformThing::back, {.label = "From the edge (0: at the back)", .unit = "m", .min = 0.0, .max = platform_width_most});
    type.field("turn", &PlatformThing::turn, {.label = "Turned by", .unit = "deg"});
}

void describe(reflect::Type<TrackPlatformBody>& type) {
    // (Its fields are its base's.)
    const auto of = []<typename M>(M PlatformFields::*field) { return static_cast<M TrackPlatformBody::*>(field); };
    type.name("TrackPlatformBody");
    type.choice("side", of(&TrackPlatformBody::side), {{PlatformSide::right, "right"}, {PlatformSide::left, "left"}}, {.label = "Side"});
    type.field("height", of(&TrackPlatformBody::height),
               {.label = "Height over the rail heads", .unit = "m", .min = platform_height_least, .max = platform_height_most});
    type.field("width", of(&TrackPlatformBody::width), {.label = "Width", .unit = "m", .min = platform_width_least, .max = platform_width_most});
    type.choice("surface", of(&TrackPlatformBody::surface),
                {{PlatformSurface::asphalt, "asphalt"}, {PlatformSurface::paving, "paving"}, {PlatformSurface::slabs, "slabs"}}, {.label = "Surface"});
    type.field("island", of(&TrackPlatformBody::island), {.label = "To the track beside"});
    type.choice("wall", of(&TrackPlatformBody::wall), {{PlatformWall::solid, "wall"}, {PlatformWall::posts, "posts"}}, {.label = "Under the edge"});
    type.choice("start", of(&TrackPlatformBody::start), {{PlatformEnd::ramp, "ramp"}, {PlatformEnd::stairs, "stairs"}, {PlatformEnd::wall, "wall"}},
                {.label = "Its first end"});
    type.choice("end", of(&TrackPlatformBody::end), {{PlatformEnd::ramp, "ramp"}, {PlatformEnd::stairs, "stairs"}, {PlatformEnd::wall, "wall"}},
                {.label = "Its last end"});
    type.field("railing", of(&TrackPlatformBody::railing), {.label = "Railing"});
    type.field("warning", of(&TrackPlatformBody::warning), {.label = "Yellow line and tactile strip"});
    type.field("edge", of(&TrackPlatformBody::edge), {.label = "Its edge from the track's axis (0: by the clearance)", .unit = "m", .min = 0.0, .max = 10.0});
    type.field("material", of(&TrackPlatformBody::material), {.label = "Its own material", .asset = "material"});
    type.field("material_size", of(&TrackPlatformBody::material_size), {.label = "Its picture covers", .unit = "m", .min = 0.1, .max = 100.0});
    type.field("things", of(&TrackPlatformBody::things), {.label = "Lamps, benches, bins"});
}

void register_platform_components(scene::Registry& registry) { registry.add<TrackPlatformBody>(); }

bool PlatformThing::operator==(const PlatformThing& o) const {
    return model.path == o.model.path && step == o.step && first == o.first && back == o.back && turn == o.turn;
}
bool PlatformFields::operator==(const PlatformFields& o) const {
    return side == o.side && height == o.height && width == o.width && surface == o.surface && island == o.island && wall == o.wall && start == o.start
        && end == o.end && railing == o.railing && warning == o.warning && edge == o.edge && material.path == o.material.path && material_size == o.material_size
        && things == o.things;
}

bool is_platform_body(const scene::Object& object) noexcept { return object.get<TrackPlatformBody>() != nullptr; }

std::vector<TrackPose> track_poses(const scene::Scene& scene, const PieceSource& pieces, const TrackSpot& from, const bool reversed, const std::size_t count,
                                   const double step) {
    return run_along(scene, pieces, from, reversed, count, step).poses;
}

double platform_clearance(const double height) noexcept { return height <= platform_low + 1e-6 ? 1.745 : 1.920; }
double platform_widening(const double curvature) noexcept { return 36.0 * std::abs(curvature); }

// ---- The scene ------------------------------------------------------------------

struct PlatformScene::Impl {
    const scene::Scene& scene;
    const PieceSource& pieces;
    std::optional<TrackPathIndex> tracks;
};
PlatformScene::PlatformScene(const scene::Scene& scene, const PieceSource& pieces) : impl_(new Impl{scene, pieces, std::nullopt}) {}
PlatformScene::~PlatformScene() = default;
const TrackPathIndex& PlatformScene::tracks() const {
    if (!impl_->tracks) impl_->tracks = index_track_paths(impl_->scene, impl_->pieces);
    return *impl_->tracks;
}

// ---- The line --------------------------------------------------------------------

PlatformLine::PlatformLine(const scene::Object& object, const PlatformScene& platforms) {
    const auto* attachment = object.get<TrackAttachment>();
    const auto* stretch = object.get<TrackPlatform>();
    const auto* body = object.get<TrackPlatformBody>();
    if (!attachment || !stretch || !body || !(stretch->length >= 1.0)) return;
    const auto& scene = platforms.impl().scene;
    const auto& pieces = platforms.impl().pieces;
    const double length = (std::min)(stretch->length, 5000.0);
    const auto along = static_cast<std::size_t>(std::ceil(length / sample_step));
    step_ = length / static_cast<double>(along);
    const auto past = static_cast<std::size_t>(std::ceil(past_ends / step_));
    first_ = -step_ * static_cast<double>(past);

    // The track there, and past both ends; where it ends, straight on.
    const auto spot = spot_of(*attachment);
    auto on = run_along(scene, pieces, spot, attachment->reversed, along + past, step_);
    if (on.poses.empty()) return;
    const auto before = run_along(scene, pieces, spot, !attachment->reversed, past, step_);
    const std::size_t count = past + along + past + 1;
    poses_.reserve(count);
    const auto straight_on = [](TrackPose pose, const double by) {
        const auto way = ahead(pose.heading);
        pose.position += glm::dvec3{way.x * by, pose.grade * by, way.y * by};
        pose.curvature = 0.0;
        return pose;
    };
    for (std::size_t i = past; i > 0; --i) {
        if (i < before.poses.size()) poses_.push_back(turned(before.poses[i]));
        else if (before.poses.size() > 1) poses_.push_back(straight_on(turned(before.poses.back()), -step_ * static_cast<double>(i + 1 - before.poses.size())));
        else poses_.push_back(straight_on(on.poses.front(), -step_ * static_cast<double>(i)));
    }
    for (std::size_t i = 0; i <= along + past; ++i)
        poses_.push_back(i < on.poses.size() ? on.poses[i] : straight_on(on.poses.back(), step_ * static_cast<double>(i + 1 - on.poses.size())));
    for (const auto& under : on.under)
        if (under.from < length) under_.push_back(under);

    // Its edge: the clearance, more for the curves.
    const double side = body->side == PlatformSide::left ? -1.0 : 1.0;
    const double height = std::clamp(body->height, platform_height_least, platform_height_most);
    const double own = body->edge > 0.0 ? body->edge : platform_clearance(height);
    std::vector<double> bend(count);
    for (std::size_t i = 0; i < count; ++i) bend[i] = platform_widening(poses_[i].curvature);
    bend = led_in(bend, static_cast<std::size_t>(std::ceil(lead / step_)));
    places_.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        auto& place = places_[i];
        const auto& pose = poses_[i];
        place.edge = over_track(pose, side * (own + bend[i]), height);
        place.back = right(pose.heading) * side;
        place.heading = pose.heading;
        place.width = std::clamp(body->width, platform_width_least, platform_width_most);
        place.far_height = place.edge.y - side_fall * place.width;
        place.ground = pose.position.y - track_bed;
    }

    // An island's other edge: the nearest track beyond it.
    if (body->island) {
        struct Other {
            TrackPose pose;
            double wide = 0.0; // its axis to our edge
        };
        std::vector<std::vector<Other>> beside;
        const auto middle = plan_of(poses_[past + along / 2].position);
        const double around = length * 0.5 + past_ends + platform_island_reach;
        for (const auto& entry : platforms.tracks().entries) {
            if (!entry.line.pose || glm::length(plan_of(entry.start) - middle) > around + entry.line.length) continue;
            std::vector<Other> run;
            const auto end_run = [&] {
                if (run.size() > 1) {
                    std::vector<double> more(run.size());
                    for (std::size_t i = 0; i < run.size(); ++i) more[i] = platform_widening(run[i].pose.curvature);
                    more = led_in(more, static_cast<std::size_t>(std::ceil(lead / beside_step)));
                    for (std::size_t i = 0; i < run.size(); ++i) run[i].wide = own + more[i];
                    beside.push_back(std::move(run));
                }
                run.clear();
            };
            for (double s = 0.0;;) {
                const auto pose = entry.line.pose(s);
                const double away = glm::length(plan_of(pose.position) - middle) - around;
                if (away > 0.0) end_run();
                else run.push_back({pose, 0.0});
                if (s >= entry.line.length) break;
                s = (std::min)(s + (std::max)(away, beside_step), entry.line.length);
            }
            end_run();
        }
        std::vector<std::optional<std::pair<double, double>>> found(count); // the width, the height there
        const auto every = (std::max)(std::size_t{1}, static_cast<std::size_t>(std::lround(2.0 / step_)));
        for (std::size_t i = 0; i < count; i += every) {
            const auto from = plan_of(poses_[i].position);
            const auto out = places_[i].back;
            double nearest = platform_island_reach;
            for (const auto& run : beside)
                for (std::size_t k = 1; k < run.size(); ++k) {
                    // from + out * t = a + d * u
                    const auto a = plan_of(run[k - 1].pose.position) - from, d = plan_of(run[k].pose.position) - plan_of(run[k - 1].pose.position);
                    const double cross = out.x * d.y - out.y * d.x, long_ = glm::length(d);
                    if (std::abs(cross) < 0.5 * long_) continue; // not along ours
                    const double u = (out.y * a.x - out.x * a.y) / cross;
                    if (u < 0.0 || u > 1.0) continue;
                    const double t = glm::dot(a + d * u, out);
                    if (t < beside_least || t >= nearest) continue;
                    nearest = t;
                    const auto pose = pose_between(run[k - 1].pose, run[k].pose, u);
                    const double wide = between(run[k - 1].wide, run[k].wide, u);
                    const double towards = glm::dot(right(pose.heading), out) > 0.0 ? -1.0 : 1.0; // its side we are on
                    const double lean = std::abs(cross) / long_;
                    found[i] = std::pair{t - wide / lean - glm::dot(plan_of(places_[i].edge) - from, out), over_track(pose, towards * wide, height).y};
                }
        }
        std::vector<std::size_t> known;
        for (std::size_t i = 0; i < count; ++i)
            if (found[i]) known.push_back(i);
        alone_ = known.empty();
        if (alone_) {
            for (auto& place : places_) place.far_height = place.edge.y;
        } else {
            for (std::size_t i = 0, k = 0; i < count; ++i) {
                while (k + 1 < known.size() && known[k + 1] <= i) ++k;
                const auto a = known[k], b = known[(std::min)(k + 1, known.size() - 1)];
                const double t = i <= a || a == b ? 0.0 : (std::min)(1.0, static_cast<double>(i - a) / static_cast<double>(b - a));
                places_[i].width = between(found[a]->first, found[b]->first, t);
                places_[i].far_height = between(found[a]->second, found[b]->second, t);
            }
            // Where another track comes in between it narrows before it.
            for (std::size_t i = 1; i < count; ++i) places_[i].width = (std::min)(places_[i].width, places_[i - 1].width + width_grows * step_);
            for (std::size_t i = count - 1; i-- > 0;) places_[i].width = (std::min)(places_[i].width, places_[i + 1].width + width_grows * step_);
            for (auto& place : places_) place.width = (std::max)(place.width, least_shown);
        }
    }
    if (body->island)
        for (auto& place : places_) place.crown = side_fall;
    narrowest_ = std::numeric_limits<double>::infinity();
    for (std::size_t i = past; i <= past + along; ++i) narrowest_ = (std::min)(narrowest_, places_[i].width);

    Hash hash;
    for (const auto& p : places_)
        for (const double v : {p.edge.x, p.edge.y, p.edge.z, p.back.x, p.back.y, p.width, p.far_height, p.crown, p.ground}) hash.add(v);
    key_ = hash.value;
    length_ = length;
}

double PlatformPlace::top(const double from_edge) const noexcept {
    const double on = std::clamp(from_edge, 0.0, width);
    return edge.y + (far_height - edge.y) * (width > 0.0 ? on / width : 0.0) + crown * (std::min)(on, width - on);
}

PlatformPlace PlatformLine::at(const double along) const {
    if (places_.empty()) return {};
    const double x = std::clamp((along - first_) / step_, 0.0, static_cast<double>(places_.size() - 1));
    const auto i = (std::min)(static_cast<std::size_t>(x), places_.size() - 1);
    const double t = x - static_cast<double>(i);
    const auto &a = places_[i], &b = places_[(std::min)(i + 1, places_.size() - 1)];
    PlatformPlace out;
    out.edge = between(a.edge, b.edge, t);
    out.back = glm::normalize(between(a.back, b.back, t));
    out.heading = angle_mix(a.heading, b.heading, t);
    out.width = between(a.width, b.width, t);
    out.far_height = between(a.far_height, b.far_height, t);
    out.crown = a.crown;
    out.ground = between(a.ground, b.ground, t);
    return out;
}

TrackPose PlatformLine::track(const double along) const {
    if (poses_.empty()) return {};
    const double x = std::clamp((along - first_) / step_, 0.0, static_cast<double>(poses_.size() - 1));
    const auto i = (std::min)(static_cast<std::size_t>(x), poses_.size() - 1);
    return pose_between(poses_[i], poses_[(std::min)(i + 1, poses_.size() - 1)], x - static_cast<double>(i));
}

glm::dvec3 PlatformLine::point(const double along, const double back) const {
    const auto place = at(along);
    const auto p = plan_of(place.edge) + place.back * back;
    return {p.x, place.top(back), p.y};
}

std::vector<PlatformThingPlace> platform_things(const PlatformFields& platform, const PlatformLine& line) {
    std::vector<PlatformThingPlace> out;
    if (!line.ok()) return out;
    for (std::size_t i = 0; i < platform.things.size(); ++i) {
        const auto& thing = platform.things[i];
        if (thing.model.path.empty()) continue;
        const double step = (std::max)(thing.step, 0.5);
        for (double s = (std::max)(thing.first, 0.0); s <= line.length() + 1e-6; s += step) {
            const auto place = line.at(s);
            const double at_back = platform.island ? place.width * 0.5 : place.width - 0.6;
            const double back = std::clamp(thing.back > 0.0 ? thing.back : at_back, 0.0, place.width);
            out.push_back({i, line.point(s, back), std::atan2(-place.back.x, -place.back.y) + thing.turn * pi / 180.0});
        }
    }
    return out;
}

} // namespace openrts::track
