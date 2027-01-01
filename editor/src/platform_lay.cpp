// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/platform_lay.hpp>

#include <openrts/scene/components.hpp>
#include <openrts/track/road.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

#include <glm/geometric.hpp>

namespace openrts::editor {

namespace {

constexpr double beside = 1.0;    // m of level ground past its sides and its ends
constexpr double line_step = 4.0; // m
constexpr double road_side = 0.8; // m past a road's shoulder kept as it is

[[nodiscard]] glm::dvec2 plan_of(const glm::dvec3& p) noexcept { return {p.x, p.z}; }

struct Box {
    glm::dvec2 low{1e18}, high{-1e18};
    void add(const glm::dvec2& p) { low = glm::min(low, p), high = glm::max(high, p); }
    [[nodiscard]] bool near(const glm::dvec2& p, const double by) const { return p.x > low.x - by && p.x < high.x + by && p.y > low.y - by && p.y < high.y + by; }
};

// Places along it, `line_step` apart at most, both its ends among them.
[[nodiscard]] std::vector<double> places_of(const PlatformBed& bed) {
    const int parts = (std::max)(1, static_cast<int>(std::ceil((bed.last - bed.first) / line_step)));
    std::vector<double> out;
    for (int i = 0; i <= parts; ++i) out.push_back(bed.first + (bed.last - bed.first) * i / parts);
    return out;
}
[[nodiscard]] glm::dvec3 middle_of(const track::PlatformPlace& place, const double raise) {
    const auto p = plan_of(place.edge) + place.back * (place.width * 0.5);
    return {p.x, place.ground + raise, p.y};
}

} // namespace

std::uint64_t PlatformBed::key() const noexcept {
    std::uint64_t hash = line ? line->key() : 0;
    for (const double v : {line ? line->length() : 0.0, first, last}) {
        std::uint64_t bits = 0;
        std::memcpy(&bits, &v, sizeof bits);
        hash = (hash ^ bits) * 0x100000001b3ull;
    }
    return hash;
}

std::vector<PlatformBed> platform_beds(const scene::Scene& scene, const track::PieceSource& pieces) {
    std::vector<PlatformBed> out;
    const track::PlatformScene platforms(scene, pieces);
    for (const auto* object : scene.ordered()) {
        const auto* body = object->get<track::TrackPlatformBody>();
        if (!body || object->parent() || !object->active_in_hierarchy()) continue;
        auto line = std::make_shared<const track::PlatformLine>(*object, platforms);
        if (!line->ok()) continue;
        const track::PlatformShape shape(*body, line);
        out.push_back({object->id(), std::move(line), shape.first(), shape.last()});
    }
    return out;
}

void keep_platforms(std::vector<TrackGroundLine>& lines, const std::span<const PlatformBed> platforms, const scene::ObjectId but, const double raise) {
    // As wide as it is there: a line for each two places.
    for (const auto& bed : platforms) {
        if (bed.id == but || !bed.line) continue;
        const auto places = places_of(bed);
        for (std::size_t i = 0; i + 1 < places.size(); ++i) {
            const auto a = bed.line->at(places[i]), b = bed.line->at(places[i + 1]);
            lines.push_back({{middle_of(a, raise), middle_of(b, raise)}, false, (std::max)(a.width, b.width) * 0.5 + beside});
        }
    }
}

TrackGround ground_to_platform(const PlatformBed& platform, const std::span<const PlatformBed> platforms, const scene::Scene& scene,
                               const track::TrackPathIndex& tracks, const SampleReader& ground) {
    if (!platform.line || !platform.line->ok()) return {};
    TrackGroundSettings settings;
    double narrowest = track::platform_width_most;
    Box area;
    std::vector<TrackGroundLine> lines(1);
    std::vector<TrackGroundBox> boxes;
    const auto places = places_of(platform);
    for (const double s : places) {
        const auto place = platform.line->at(s);
        narrowest = (std::min)(narrowest, place.width);
        lines[0].points.push_back(middle_of(place, settings.below));
        area.add(plan_of(lines[0].points.back()));
    }
    settings.width = narrowest + 2.0 * beside;
    // Where it is wider than that: an island between tracks that part.
    for (const double s : places) {
        const auto place = platform.line->at(s);
        if (place.width < narrowest + 0.2) continue;
        boxes.push_back({.centre = plan_of(middle_of(place, 0.0)),
                         .along = track::ahead(place.heading),
                         .half_length = line_step * 0.5 + 0.1,
                         .half_width = place.width * 0.5 + beside,
                         .top = -1e9});
    }

    // What is there already: the tracks, the roads, the other platforms.
    const double reach = track::platform_width_most * 0.5 + settings.slope * settings.deepest + 4.0;
    const auto keep = [&](const auto& at, const double length, const double raise, const double kept) {
        std::vector<glm::dvec3> run;
        const auto end_run = [&] {
            if (run.size() >= 2) lines.push_back({std::move(run), false, kept});
            run.clear();
        };
        const int count = (std::max)(1, static_cast<int>(std::ceil(length / line_step)));
        for (int i = 0; i <= count; ++i) {
            const auto p = at(length * i / count);
            if (!area.near(plan_of(p), reach)) end_run();
            else run.push_back(p + glm::dvec3{0.0, raise, 0.0});
        }
        end_run();
    };
    for (const auto& entry : tracks.entries) {
        const double length = entry.line.length;
        if (!(length > 0.0) || !entry.line.pose || !area.near(plan_of(entry.start), reach + length)) continue;
        keep([&](const double s) { return entry.line.pose(s).position; }, length, 0.0, 0.0);
    }
    const scene::Transform route;
    for (const auto* object : scene.ordered()) {
        const auto* road = object->get<track::TrackRoad>();
        if (!road) continue;
        const auto line = track::RoadLine(*road).moved(object->transform(), route);
        if (!line.ok()) continue;
        const auto [first, last] = track::road_extent(*road, line.length());
        keep([&](const double s) { return line.at(first + s).position; }, last - first, settings.below - track::road_bed_depth(*road),
             road->width * 0.5 + road->shoulder + road_side);
    }
    std::vector<PlatformBed> near;
    for (const auto& other : platforms)
        if (other.id != platform.id && other.line && area.near(plan_of(other.line->at(other.line->length() * 0.5).edge), reach + other.line->length())) near.push_back(other);
    keep_platforms(lines, near, platform.id, settings.below);
    return ground_to_track(lines, boxes, settings, ground);
}

} // namespace openrts::editor
