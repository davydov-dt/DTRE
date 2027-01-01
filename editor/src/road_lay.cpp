// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/road_lay.hpp>

#include <openrts/assets/terrain_tile.hpp>
#include <openrts/scene/components.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

namespace openrts::editor {

using track::RoadLine;
using track::TrackRoad;

namespace {

constexpr double degree = std::numbers::pi / 180.0;
// Where the ground is as a road left it: a tile's heights are kept in steps.
constexpr double same_height = 0.03;
// The bed beside the shoulders, m: the ground's samples are 2 m apart, a
// slope begun nearer would come up through the shoulder.
constexpr double bed_beside = 1.6;
constexpr double track_below = 0.05; // the ground under a track's base (TrackGroundSettings::below)
constexpr double line_step = 4.0;
constexpr double deck_wide = 2.0;   // each side of the track's axis the ground is this ...
constexpr double under_deck = 0.15; // ... far under a crossing's deck: its grooves show no grass

[[nodiscard]] glm::dvec2 plan_of(const glm::dvec3& p) noexcept { return {p.x, p.z}; }
[[nodiscard]] double rounded(const double v, const double to) { return std::round(v / to) * to; }

struct Box {
    glm::dvec2 low{1e18}, high{-1e18};
    void add(const glm::dvec2& p) { low = glm::min(low, p), high = glm::max(high, p); }
    [[nodiscard]] bool meets(const Box& other, const double by) const {
        return low.x - by <= other.high.x && other.low.x - by <= high.x && low.y - by <= other.high.y && other.low.y - by <= high.y;
    }
};
[[nodiscard]] Box box_of(const RoadLine& line) {
    Box box;
    const int parts = (std::max)(1, static_cast<int>(std::ceil(line.length() / 10.0)));
    for (int i = 0; i <= parts; ++i) box.add(line.plan(line.length() * i / parts).position);
    return box;
}

// Another road as this one sees it.
struct Other {
    const scene::Object* object = nullptr;
    const TrackRoad* road = nullptr;
    RoadLine line;      // in this road's space
    bool older = false; // earlier in the scene
};
[[nodiscard]] std::vector<Other> others_of(const scene::Object& road, const RoadLine& line, const scene::Scene& scene, const double within) {
    std::vector<Other> out;
    const auto own = box_of(line);
    bool older = true;
    for (const auto* object : scene.ordered()) {
        if (object == &road) older = false;
        const auto* other = object->get<TrackRoad>();
        if (!other || object == &road) continue;
        auto theirs = RoadLine(*other).moved(object->transform(), road.transform());
        if (!theirs.ok() || !own.meets(box_of(theirs), within)) continue;
        out.push_back({object, other, std::move(theirs), older});
    }
    return out;
}

// Of two roads across each other the one of the better surface goes on, then
// the wider one, then the older: whichever was changed last.
[[nodiscard]] bool goes_through(const TrackRoad& other, const TrackRoad& road, const bool older) {
    const auto rank = [](const TrackRoad& r) { return std::pair{r.surface == track::RoadSurface::asphalt || r.surface == track::RoadSurface::slabs ? 2 : r.surface == track::RoadSurface::gravel ? 1 : 0, r.width}; };
    return rank(other) != rank(road) ? rank(other) > rank(road) : older;
}

[[nodiscard]] std::vector<track::RoadJoin> joins_of(const scene::Object& road, const RoadLine& line, const std::vector<Other>& others) {
    std::vector<track::OtherRoad> to;
    for (const auto& other : others)
        to.push_back({other.object->id(), &other.line, other.road->width, goes_through(*other.road, *road.get<TrackRoad>(), other.older)});
    return track::find_road_joins(line, road.get<TrackRoad>()->width, to);
}

[[nodiscard]] std::vector<track::RoadCrossing> crossings_of(const scene::Object& road, const RoadLine& line, const track::TrackPathIndex& tracks,
                                                            const SampleReader& ground) {
    const scene::Transform route;
    const auto& origin = road.transform().position;
    auto found = track::find_road_crossings(line.moved(road.transform(), route), tracks,
                                            [&](const glm::dvec2& p) { return grid_height(ground, {p.x, p.y}); });
    for (auto& crossing : found)
        for (int k = 0; k < 3; ++k) crossing.place[k] = rounded(crossing.place[k] - origin[k], 0.001);
    return found;
}

[[nodiscard]] bool near(const double a, const double b, const double by) { return std::abs(a - b) <= by; }

// Its end at another road's end, no more than this apart: one goes on as
// the other.
constexpr double ends_meet = 1.0;

} // namespace

void settle_road(scene::Object& road) {
    auto* fields = road.get<TrackRoad>();
    if (!fields) return;
    auto& transform = road.transform();
    const glm::dquat turn(transform.rotation);
    const glm::dvec3 size(transform.scale);
    const bool turned = std::abs(std::abs(turn.w) - 1.0) > 1e-7, sized = glm::length(size - 1.0) > 1e-6;
    if (!turned && !sized) return;
    const double flat = (std::abs(size.x) + std::abs(size.z)) * 0.5;
    for (auto& point : fields->points) {
        point.place = turn * (point.place * size);
        for (int k = 0; k < 3; ++k) point.place[k] = rounded(point.place[k], 0.001);
        point.radius *= flat;
    }
    transform.rotation = glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
    transform.scale = glm::vec3{1.0f};
}

void join_road(scene::Object& road, const scene::Scene& scene) {
    auto* fields = road.get<TrackRoad>();
    if (!fields) return;
    const RoadLine line(*fields);
    fields->joins = line.ok() ? joins_of(road, line, others_of(road, line, scene, 20.0)) : std::vector<track::RoadJoin>{};
}

void lay_road(scene::Object& road, const scene::Scene& scene, const track::TrackPathIndex& tracks, const SampleReader& ground) {
    auto* fields = road.get<TrackRoad>();
    if (!fields) return;
    settle_road(road);
    fields->levels.clear();
    const RoadLine line(*fields);
    if (!line.ok()) {
        fields->crossings.clear();
        fields->joins.clear();
        return;
    }
    const auto& origin = road.transform().position;
    fields->crossings = crossings_of(road, line, tracks, ground);
    const auto others = others_of(road, line, scene, 20.0);
    fields->joins = joins_of(road, line, others);

    // The ground along it; where there is none, as beside.
    const auto count = track::road_level_count(line.length());
    const double step = line.length() / static_cast<double>(count - 1);
    std::vector<std::optional<double>> found(count);
    std::optional<double> any;
    for (std::size_t i = 0; i < count; ++i) {
        const auto p = line.plan(step * static_cast<double>(i)).position + plan_of(origin);
        if (const auto level = grid_height(ground, {p.x, p.y})) {
            found[i] = *level + road_lift - origin.y;
            if (!any) any = found[i];
        }
    }
    std::vector<double> levels(count);
    double last = any.value_or(line.height(0.0));
    for (std::size_t i = 0; i < count; ++i) levels[i] = last = found[i].value_or(last);

    // The tracks' rail heads, the other roads' surfaces.
    std::vector<track::RoadHold> holds;
    for (const auto& c : fields->crossings) {
        const double off = line.plan(c.at).heading - c.heading * degree; // the road's way from the track's
        holds.push_back({c.at, c.place.y, c.grade * std::cos(off) + c.tilt * std::sin(off)});
    }
    for (const auto& join : fields->joins)
        for (const auto& other : others)
            if (other.object->id() == join.road.id) {
                const auto there = other.line.at(join.road_at);
                holds.push_back({join.at, there.position.y, there.grade * std::cos(line.plan(join.at).heading - there.heading)});
            }
    for (const bool end : {false, true}) {
        const double at = end ? line.length() : 0.0;
        const auto here = line.plan(at);
        for (const auto& other : others)
            for (const bool their : {false, true}) {
                const auto there = other.line.at(their ? other.line.length() : 0.0);
                if (glm::length(plan_of(there.position) - here.position) > ends_meet) continue;
                holds.push_back({at, there.position.y, there.grade * std::cos(here.heading - there.heading)});
            }
    }
    levels = track::road_levels(line.length(), levels, holds, fields->smooth, fields->steepest / 1000.0);
    for (auto& level : levels) level = rounded(level, 0.001);
    fields->levels = std::move(levels);
    // The points on the road: what an editor's list of them shows.
    const RoadLine laid(*fields);
    for (std::size_t i = 0; i < fields->points.size() && i < laid.corners().size(); ++i)
        fields->points[i].place.y = rounded(laid.height(laid.corners()[i].at), 0.001);
}

bool road_stale(const scene::Object& road, const scene::Scene& scene, const track::TrackPathIndex& tracks, const SampleReader& ground) {
    const auto* fields = road.get<TrackRoad>();
    if (!fields) return false;
    const RoadLine line(*fields);
    if (!line.ok()) return false;
    const auto crossings = crossings_of(road, line, tracks, ground);
    const auto same_crossing = [](const track::RoadCrossing& a, const track::RoadCrossing& b) {
        return a.track.id == b.track.id && a.path == b.path && near(a.at, b.at, 0.02) && glm::length(a.place - b.place) < 0.005
            && near(a.heading, b.heading, 0.05) && near(a.grade, b.grade, 1e-4) && near(a.tilt, b.tilt, 1e-4) && near(a.curvature, b.curvature, 1e-6);
    };
    if (!std::equal(crossings.begin(), crossings.end(), fields->crossings.begin(), fields->crossings.end(), same_crossing)) return true;
    const auto others = others_of(road, line, scene, 20.0);
    const auto joins = joins_of(road, line, others);
    return !std::equal(joins.begin(), joins.end(), fields->joins.begin(), fields->joins.end(), [](const track::RoadJoin& a, const track::RoadJoin& b) {
        return a.road.id == b.road.id && a.kind == b.kind && near(a.at, b.at, 0.02) && near(a.road_at, b.road_at, 0.02);
    });
}

bool road_lies_otherwise(const track::RoadFields& a, const track::RoadFields& b) {
    return a.surface != b.surface || a.width != b.width || a.shoulder != b.shoulder || a.smooth != b.smooth || a.steepest != b.steepest || a.join_radius != b.join_radius
        || a.points != b.points || a.levels != b.levels || a.crossings != b.crossings || a.joins != b.joins;
}

TrackGround ground_to_road(const scene::Object& road, const scene::Scene& scene, const track::TrackPathIndex& tracks, const SampleReader& ground,
                           const std::span<const PlatformBed> platforms) {
    const auto* fields = road.get<TrackRoad>();
    if (!fields) return {};
    const RoadLine line(*fields);
    if (!line.ok()) return {};
    const auto& origin = road.transform().position;
    TrackGroundSettings settings;
    settings.width = fields->width + 2.0 * (fields->shoulder + bed_beside);
    settings.slope = road_ground_slope;
    settings.below = track::road_bed_depth(*fields);

    std::vector<TrackGroundLine> lines(1);
    Box area;
    const auto [from, to] = track::road_extent(*fields, line.length());
    // The bed under its lowest place across: by a deck or another road it is
    // not its own section (track::road_bed_depth).
    const track::RoadScene roads(scene);
    const track::RoadShape shape(*fields, line, roads.setting(road));
    const double half = fields->width * 0.5, body = half + fields->shoulder;
    // Every line_step, and at each deck's edges and middle: it lies lower there.
    const auto decks = shape.decks();
    const auto on_deck = [&](const double s) {
        return std::any_of(decks.begin(), decks.end(), [&](const std::size_t d) {
            const auto& c = fields->crossings[d];
            return std::abs((s - c.at) * std::sin(line.plan(c.at).heading - c.heading * degree)) < deck_wide;
        });
    };
    std::vector<double> places;
    const int parts = (std::max)(1, static_cast<int>(std::ceil((to - from) / line_step)));
    for (int i = 0; i <= parts; ++i) places.push_back(from + (to - from) * i / parts);
    for (const auto d : decks) {
        const auto& c = fields->crossings[d];
        const double wide = deck_wide / (std::max)(std::abs(std::sin(line.plan(c.at).heading - c.heading * degree)), 0.2);
        for (const double off : {-wide - 1.0, -wide + 0.01, 0.0, wide - 0.01, wide + 1.0})
            if (c.at + off > from && c.at + off < to) places.push_back(c.at + off);
    }
    std::sort(places.begin(), places.end());
    places.erase(std::unique(places.begin(), places.end(), [](const double a, const double b) { return b - a < 0.05; }), places.end());
    for (const double s : places) {
        const auto p = line.plan(s).position;
        double lowest = std::numeric_limits<double>::infinity();
        for (const double q : {-body, -half, -half * 0.5, 0.0, half * 0.5, half, body}) lowest = (std::min)(lowest, shape.surface(s, q));
        lines[0].points.push_back(origin + glm::dvec3{p.x, lowest - (on_deck(s) ? under_deck : track::road_bed_margin) + settings.below, p.y});
        area.add(plan_of(lines[0].points.back()));
    }
    const double reach = settings.width * 0.5 + settings.slope * settings.deepest + 4.0;

    // The mouths: as wide as their arcs.
    std::vector<TrackGroundBox> boxes;
    const auto others = others_of(road, line, scene, reach);
    for (const auto& join : fields->joins)
        for (const auto& other : others) {
            if (other.object->id() != join.road.id) continue;
            const auto here = line.plan(join.at);
            const auto way = track::ahead(here.heading);
            const double sine = (std::max)(std::abs(std::sin(here.heading - other.line.plan(join.road_at).heading)), 0.3);
            const double out = (other.road->width * 0.5 + fields->join_radius) / sine;
            for (const int side : {-1, 1}) {
                if ((side < 0 && join.kind == track::RoadJoinKind::start) || (side > 0 && join.kind == track::RoadJoinKind::end)) continue;
                const auto centre = here.position + way * (out * 0.5 * side) + plan_of(origin);
                boxes.push_back({.centre = centre,
                                 .along = way,
                                 .half_length = out * 0.5,
                                 .half_width = settings.width * 0.5 + fields->join_radius * 0.6,
                                 .top = -1e9});
            }
        }

    // What is there already: the tracks, the platforms, the other roads.
    {
        std::vector<PlatformBed> near;
        for (const auto& bed : platforms) {
            Box there;
            there.add(plan_of(bed.line->at(bed.line->length() * 0.5).edge));
            if (area.meets(there, reach + bed.line->length())) near.push_back(bed);
        }
        keep_platforms(lines, near, 0, settings.below);
    }
    const auto beside = [&](const auto& at, const double length, const double raise, const double kept) {
        std::vector<glm::dvec3> run;
        const auto end_run = [&] {
            if (run.size() >= 2) lines.push_back({std::move(run), false, kept});
            run.clear();
        };
        const int count = (std::max)(1, static_cast<int>(std::ceil(length / line_step)));
        for (int i = 0; i <= count; ++i) {
            const auto p = at(length * i / count);
            Box here;
            here.add(plan_of(p));
            if (!area.meets(here, reach)) end_run();
            else run.push_back(p + glm::dvec3{0.0, raise, 0.0});
        }
        end_run();
    };
    for (const auto& entry : tracks.entries) {
        const double length = entry.line.length;
        if (!(length > 0.0) || !entry.line.pose) continue;
        Box start;
        start.add(plan_of(entry.start));
        if (!area.meets(start, reach + length)) continue;
        beside([&](const double s) { return entry.line.pose(s).position; }, length, settings.below - track_below, 0.0);
    }
    for (const auto& other : others) {
        const auto [first, last] = track::road_extent(*other.road, other.line.length());
        beside(
            [&](const double s) {
                const auto p = other.line.plan(first + s).position;
                return origin + glm::dvec3{p.x, other.line.height(first + s), p.y};
            },
            last - first, settings.below - track::road_bed_depth(*other.road), other.road->width * 0.5 + other.road->shoulder + 0.8);
    }
    return ground_to_track(lines, boxes, settings, ground);
}

// ---- The ground while roads are laid ---------------------------------------

std::optional<double> RoadGroundWork::sample(const std::int64_t column, const std::int64_t row) const {
    if (const auto it = given_.find(key_of(column, row)); it != given_.end()) return it->second.height;
    return terrain_ ? terrain_(column, row) : std::nullopt;
}

void RoadGroundWork::take_away(const std::span<const RoadGroundSample> of_road) {
    for (const auto& s : of_road)
        if (const auto now = sample(s.column, s.row); now && std::abs(*now - s.after) < same_height)
            given_.insert_or_assign(key_of(s.column, s.row), GroundSample{s.column, s.row, s.before});
}

std::vector<RoadGroundSample> RoadGroundWork::put(const TrackGround& ground) {
    std::vector<RoadGroundSample> out;
    out.reserve(ground.samples.size());
    for (const auto& s : ground.samples) {
        const auto was = sample(s.column, s.row);
        if (!was) continue;
        out.push_back({s.column, s.row, static_cast<float>(*was), static_cast<float>(s.height)});
        given_.insert_or_assign(key_of(s.column, s.row), s);
    }
    return out;
}

std::vector<GroundSample> RoadGroundWork::samples() const {
    std::vector<GroundSample> out;
    out.reserve(given_.size());
    for (const auto& [key, s] : given_)
        if (const auto was = terrain_ ? terrain_(s.column, s.row) : std::nullopt; was && std::abs(*was - s.height) > 1e-4) out.push_back(s);
    std::sort(out.begin(), out.end(), [](const GroundSample& a, const GroundSample& b) { return a.row != b.row ? a.row < b.row : a.column < b.column; });
    return out;
}

} // namespace openrts::editor
