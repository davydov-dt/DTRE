// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/fence.hpp>

#include "structure_builder.hpp"

#include <openrts/track/geometry.hpp>
#include <openrts/track/platform_body.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include <glm/geometric.hpp>

namespace openrts::track {

namespace {

constexpr double along_track_step = 1.0; // m: the track's way taken so often
constexpr double shortest = 0.5;
constexpr double least_span = 0.6; // m between two posts, beside a gate

glm::dvec2 plan_of(const glm::dvec3& p) { return {p.x, p.z}; }

} // namespace

// ---- Descriptions ------------------------------------------------------------

void describe(reflect::Type<FencePoint>& type) {
    type.name("FencePoint");
    type.field("place", &FencePoint::place, {.label = "Place", .unit = "m"});
}

void describe(reflect::Type<FenceGate>& type) {
    type.name("FenceGate");
    type.field("at", &FenceGate::at, {.label = "Along the fence", .unit = "m", .min = 0.0});
    type.field("width", &FenceGate::width, {.label = "Its width", .unit = "m", .min = fence_gate_least, .max = fence_gate_most});
}

void describe(reflect::Type<TrackFence>& type) {
    // (Its fields are its base's.)
    const auto of = []<typename M>(M FenceFields::*field) { return static_cast<M TrackFence::*>(field); };
    type.name("TrackFence");
    type.choice("kind", of(&TrackFence::kind),
                {{FenceKind::concrete, "concrete"}, {FenceKind::sheet, "sheet"}, {FenceKind::mesh, "mesh"}, {FenceKind::railing, "railing"}, {FenceKind::wall, "wall"}},
                {.label = "Kind"});
    type.field("height", of(&TrackFence::height), {.label = "Its height", .unit = "m", .min = fence_height_least, .max = fence_height_most});
    type.field("step", of(&TrackFence::step), {.label = "Between posts", .unit = "m", .min = fence_step_least, .max = fence_step_most});
    type.field("stepped", of(&TrackFence::stepped), {.label = "In steps on a slope"});
    type.choice("paint", of(&TrackFence::paint), {{FencePaint::green, "green"}, {FencePaint::brown, "brown"}, {FencePaint::grey, "grey"}}, {.label = "The sheets' colour"});
    type.field("material", of(&TrackFence::material), {.label = "Its own material", .asset = "material"});
    type.field("material_size", of(&TrackFence::material_size), {.label = "Its picture covers", .unit = "m", .min = 0.1, .max = 100.0});
    type.field("points", of(&TrackFence::points), {.label = "Points"});
    type.field("length", of(&TrackFence::length), {.label = "Its length along the track", .unit = "m", .min = 0.0, .max = fence_longest});
    type.field("gates", of(&TrackFence::gates), {.label = "Gates"});
    type.field("levels", of(&TrackFence::levels), {.label = "The ground along it", .unit = "m"});
}

void register_fence_components(scene::Registry& registry) { registry.add<TrackFence>(); }

bool FenceFields::operator==(const FenceFields& o) const {
    return kind == o.kind && height == o.height && step == o.step && stepped == o.stepped && paint == o.paint && material.path == o.material.path
        && material_size == o.material_size && points == o.points && length == o.length && gates == o.gates && levels == o.levels;
}

bool is_fence_object(const scene::Object& object) noexcept { return object.get<TrackFence>() != nullptr; }

double fence_height_of(const FenceKind kind) noexcept {
    switch (kind) {
    case FenceKind::concrete: return 2.5;
    case FenceKind::sheet: return 2.2;
    case FenceKind::mesh: return 2.0;
    case FenceKind::railing: return 1.1;
    case FenceKind::wall: return 1.0;
    }
    return 2.0;
}
double fence_step_of(const FenceKind kind) noexcept {
    switch (kind) {
    case FenceKind::concrete: return 4.0;
    case FenceKind::sheet:
    case FenceKind::mesh: return 2.5;
    case FenceKind::railing: return 2.0;
    case FenceKind::wall: return 6.0;
    }
    return 2.5;
}
bool fence_stepped_of(const FenceKind kind) noexcept { return kind == FenceKind::concrete || kind == FenceKind::sheet; }

// ---- The line --------------------------------------------------------------------

FenceLine::FenceLine(const scene::Object& object, const scene::Scene& scene, const PieceSource& pieces) {
    const auto* fence = object.get<TrackFence>();
    if (!fence) return;
    const auto& transform = object.transform();
    base_ = transform.position.y;
    const auto put = [&](const glm::dvec2& p) {
        const double step = plan_.empty() ? 0.0 : glm::length(p - plan_.back());
        if (!plan_.empty() && step < 1e-3) return;
        along_.push_back(plan_.empty() ? 0.0 : along_.back() + step);
        plan_.push_back(p);
    };
    const auto* attachment = object.get<TrackAttachment>();
    if (fence->points.empty() && attachment) {
        if (!(fence->length >= shortest)) return;
        const double wanted = (std::min)(fence->length, fence_longest);
        const auto count = static_cast<std::size_t>(std::ceil(wanted / along_track_step));
        const double step = wanted / static_cast<double>(count);
        const double aside = attachment->sideways * (attachment->side == TrackSide::left ? -1.0 : 1.0);
        for (const auto& pose : track_poses(scene, pieces, spot_of(*attachment), attachment->reversed, count, step))
            put(plan_of(pose.position) + right(pose.heading) * aside);
    } else {
        for (const auto& p : fence->points) put(plan_of(transform.position + glm::dquat(transform.rotation) * (glm::dvec3(transform.scale) * p.place)));
        for (std::size_t i = 1; i + 1 < plan_.size(); ++i) corners_.push_back(along_[i]);
    }
    if (plan_.size() < 2 || along_.back() < shortest) return;
    length_ = (std::min)(along_.back(), fence_longest);
    levels_ = fence->levels;
    for (auto& y : levels_) y += base_;
    Hash hash;
    for (const auto& p : plan_) hash.add(p.x), hash.add(p.y);
    key_ = hash.value;
}

FenceLine::Place FenceLine::at(const double along) const {
    Place out;
    if (plan_.size() < 2) return out;
    const double s = std::clamp(along, 0.0, length_);
    const auto next = std::upper_bound(along_.begin() + 1, along_.end() - 1, s);
    const auto i = static_cast<std::size_t>(next - along_.begin());
    const auto d = plan_[i] - plan_[i - 1];
    const double long_ = along_[i] - along_[i - 1];
    out.plan = plan_[i - 1] + d * std::clamp((s - along_[i - 1]) / long_, 0.0, 1.0);
    out.heading = std::atan2(d.x, d.y);
    out.ground = base_;
    if (levels_.size() == 1) out.ground = levels_.front();
    else if (levels_.size() > 1) {
        const double x = s / length_ * static_cast<double>(levels_.size() - 1);
        const auto k = (std::min)(static_cast<std::size_t>(x), levels_.size() - 2);
        const double t = x - static_cast<double>(k);
        out.ground = levels_[k] + (levels_[k + 1] - levels_[k]) * t;
    }
    return out;
}

glm::dvec3 FenceLine::point(const double along) const {
    const auto place = at(along);
    return {place.plan.x, place.ground, place.plan.y};
}

FenceLine::Near FenceLine::nearest(const glm::dvec2& place) const {
    Near out;
    for (std::size_t i = 1; i < plan_.size(); ++i) {
        const auto d = plan_[i] - plan_[i - 1];
        const double t = std::clamp(glm::dot(place - plan_[i - 1], d) / glm::dot(d, d), 0.0, 1.0);
        const double away = glm::length(place - (plan_[i - 1] + d * t));
        if (away < out.distance) out = {along_[i - 1] + (along_[i] - along_[i - 1]) * t, away};
    }
    return out;
}

std::size_t FenceLine::level_count() const noexcept { return ok() ? static_cast<std::size_t>(std::ceil(length_ / fence_level_step)) + 1 : 0; }
double FenceLine::level_at(const std::size_t i) const noexcept {
    const auto count = level_count();
    return count > 1 ? length_ * static_cast<double>(i) / static_cast<double>(count - 1) : 0.0;
}

// ---- Its posts ---------------------------------------------------------------------

std::vector<FenceSpan> fence_spans(const FenceFields& fence, const FenceLine& line) {
    std::vector<FenceSpan> out;
    if (!line.ok()) return out;
    const double length = line.length(), step = std::clamp(fence.step, fence_step_least, fence_step_most);
    // The gates in order, whole on the fence, clear of each other.
    std::vector<FenceSpan> gates;
    for (const auto& g : fence.gates) {
        const double half = std::clamp(g.width, fence_gate_least, fence_gate_most) * 0.5;
        if (half * 2.0 > length || g.at < 0.0 || g.at > length) continue;
        const double middle = std::clamp(g.at, half, length - half);
        gates.push_back({middle - half, middle + half, true});
    }
    std::sort(gates.begin(), gates.end(), [](const FenceSpan& a, const FenceSpan& b) { return a.from < b.from; });
    // Between two places, no post among them yet, evenly.
    const auto run = [&](const double from, const double to) {
        std::vector<double> stops{from};
        for (const double c : line.corners())
            if (c > stops.back() + 0.05 && c < to - 0.05) stops.push_back(c);
        stops.push_back(to);
        for (std::size_t i = 0; i + 1 < stops.size(); ++i) {
            const double leg = stops[i + 1] - stops[i];
            if (leg < 1e-6) continue;
            const int parts = (std::max)(1, static_cast<int>(std::lround(leg / step)));
            for (int k = 0; k < parts; ++k) out.push_back({stops[i] + leg * k / parts, stops[i] + leg * (k + 1) / parts, false});
        }
    };
    double done = 0.0;
    for (auto gate : gates) {
        if (gate.to <= done + least_span) continue;          // in the last one
        if (gate.from - done < least_span) gate.from = done; // over it, or a sliver of fence between
        else run(done, gate.from);
        if (length - gate.to < least_span) gate.to = length;
        out.push_back(gate);
        done = gate.to;
    }
    if (done < length - 1e-6) run(done, length);
    return out;
}

} // namespace openrts::track
