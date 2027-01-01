// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "road_tools.hpp"

#include "fill_tools.hpp"
#include "fill_ui.hpp"
#include "material_library.hpp"
#include "fence_tools.hpp"
#include "platform_tools.hpp"
#include "scatter.hpp"
#include "terrain_tools.hpp"
#include "track_object_common.hpp"
#include "track_object_tools.hpp"

#include <openrts/scene/components.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <limits>
#include <set>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace openrts::editor {

namespace json5 = core::json5;
using namespace objects_common;
using namespace fill_ui;
using ui::tr;
using ui::trf;
using track::RoadFields;
using track::RoadLine;
using track::RoadMarking;
using track::RoadPoint;
using track::RoadSurface;
using track::TrackRoad;

namespace {

constexpr ImU32 colour_road = IM_COL32(120, 200, 255, 235);
constexpr ImU32 colour_hover = IM_COL32(255, 255, 255, 150);
constexpr ImU32 colour_leg = IM_COL32(255, 255, 255, 90);
constexpr ImU32 colour_edge = IM_COL32(8, 14, 22, 170);
constexpr ImU32 colour_landed = IM_COL32(90, 230, 110, 255);
constexpr float grab_pixels = 10.0f;
constexpr float drag_pixels = 4.0f;
constexpr double nearest_points = 0.5; // m: nearer than this two points are one
constexpr double farthest_drawn = 4000.0;

[[nodiscard]] glm::dvec2 plan_of(const glm::dvec3& p) noexcept { return {p.x, p.z}; }
[[nodiscard]] double rounded(const double v, const double to) { return std::round(v / to) * to; }
[[nodiscard]] glm::dvec3 rounded(const glm::dvec3& p, const double to) { return {rounded(p.x, to), rounded(p.y, to), rounded(p.z, to)}; }
[[nodiscard]] float apart(const ImVec2 a, const ImVec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }

template <typename T>
using Words = std::array<std::pair<const char*, T>, 4>;
constexpr Words<RoadSurface> surface_words{
    {{"asphalt", RoadSurface::asphalt}, {"slabs", RoadSurface::slabs}, {"gravel", RoadSurface::gravel}, {"dirt", RoadSurface::dirt}}};
constexpr std::array<std::pair<const char*, RoadMarking>, 3> marking_words{
    {{"none", RoadMarking::none}, {"centre", RoadMarking::centre}, {"full", RoadMarking::full}}};
template <typename T, std::size_t n>
[[nodiscard]] const char* word_of(const std::array<std::pair<const char*, T>, n>& words, const T value) {
    for (const auto& [word, v] : words)
        if (v == value) return word;
    return words.front().first;
}
template <typename T, std::size_t n>
[[nodiscard]] T of_word(const std::array<std::pair<const char*, T>, n>& words, const std::string& word, const T otherwise) {
    for (const auto& [w, v] : words)
        if (word == w) return v;
    return otherwise;
}

[[nodiscard]] bool marked(const RoadSurface surface) { return surface == RoadSurface::asphalt || surface == RoadSurface::slabs; }

// The fields a person sets of `from` into `to`.
void put_settings(RoadFields& to, const RoadFields& from) {
    to.surface = from.surface;
    to.width = from.width;
    to.marking = from.marking;
    to.shoulder = from.shoulder;
    to.material = from.material;
    to.material_size = from.material_size;
    to.smooth = from.smooth;
    to.steepest = from.steepest;
    to.join_radius = from.join_radius;
}
[[nodiscard]] bool same_look(const RoadFields& a, const RoadFields& b) {
    return a.surface == b.surface && a.width == b.width && a.marking == b.marking && a.shoulder == b.shoulder && a.material.path == b.material.path;
}

[[nodiscard]] std::size_t places(const std::vector<RoadPoint>& points) {
    std::size_t n = 0;
    const glm::dvec3* last = nullptr;
    for (const auto& p : points)
        if (!last || glm::length(plan_of(p.place) - plan_of(*last)) > nearest_points) ++n, last = &p.place;
    return n;
}

[[nodiscard]] std::string length_words(const double length) { return trf("Length: %.0f m", length); }
[[nodiscard]] double least_crossing_sine() { return std::sin(track::road_crossing_angle * degrees); }

// A route place from MCP's {tile_x, tile_z, x, z}.
[[nodiscard]] std::optional<glm::dvec3> place_from(const json5::Value& v) {
    if (!v.is_object()) return std::nullopt;
    for (const char* needed : {"tile_x", "tile_z", "x", "z"})
        if (const auto* n = v.find(needed); !n || !n->is_number()) return std::nullopt;
    const glm::dvec3 p{number_of(v.find("tile_x"), 0) * tile_size + number_of(v.find("x"), 0), number_of(v.find("y"), 0),
                       number_of(v.find("tile_z"), 0) * tile_size + number_of(v.find("z"), 0)};
    constexpr double farthest = 16384.0 * tile_size;
    if (!(std::abs(p.x) <= farthest) || !(std::abs(p.z) <= farthest)) return std::nullopt;
    return p;
}

} // namespace

RoadFields road_settings(const RoadFields& road) {
    RoadFields out;
    put_settings(out, road);
    return out;
}

json5::Value road_settings_value(const RoadFields& road) {
    return mcp::object_value({{"surface", mcp::string_value(word_of(surface_words, road.surface))},
                              {"width", mcp::number_value(road.width)},
                              {"marking", mcp::string_value(word_of(marking_words, road.marking))},
                              {"shoulder", mcp::number_value(road.shoulder)},
                              {"material", mcp::string_value(road.material.path)},
                              {"material_size", mcp::number_value(road.material_size)},
                              {"smooth", mcp::number_value(road.smooth)},
                              {"steepest", mcp::number_value(road.steepest)},
                              {"join_radius", mcp::number_value(road.join_radius)}});
}

RoadFields road_settings_from(const json5::Value& v, RoadFields base) {
    base.surface = of_word(surface_words, string_of(v.find("surface")), base.surface);
    base.marking = of_word(marking_words, string_of(v.find("marking")), base.marking);
    base.width = std::clamp(number_of(v.find("width"), base.width), track::road_width_least, track::road_width_most);
    base.shoulder = std::clamp(number_of(v.find("shoulder"), base.shoulder), 0.0, track::road_shoulder_most);
    base.material.path = string_of(v.find("material"), base.material.path);
    base.material_size = std::clamp(number_of(v.find("material_size"), base.material_size), 0.1, 100.0);
    base.smooth = std::clamp(number_of(v.find("smooth"), base.smooth), 0.0, 500.0);
    base.steepest = std::clamp(number_of(v.find("steepest"), base.steepest), 5.0, 250.0);
    base.join_radius = std::clamp(number_of(v.find("join_radius"), base.join_radius), 1.0, 50.0);
    return base;
}

RoadTools::RoadTools(ScatterField& field) : field_(field) {}
RoadTools::~RoadTools() {
    if (world_) world_->set_before_commit({});
}

// ---- What it works on -------------------------------------------------------

scene::Scene* RoadTools::track_scene() { return world_ && world_->active() ? world_->scene(SceneKey::track_scene()) : nullptr; }

const track::TrackPathIndex& RoadTools::tracks() {
    const auto revision = world_ ? world_->track_revision() : 0;
    if (tracks_seen_ != revision) {
        tracks_seen_ = revision;
        tracks_ = {};
        if (const auto* s = track_scene()) tracks_ = track::index_track_paths(*s, world_->track_pieces());
    }
    return tracks_;
}

SampleReader RoadTools::terrain() const {
    return [this](const std::int64_t column, const std::int64_t row) -> std::optional<double> {
        return frame_ && frame_->terrain ? frame_->terrain->tiles().sample(column, row) : std::nullopt;
    };
}

// A road changed, no track: its rails are where they were.
void RoadTools::road_changed() {
    const bool good = tracks_seen_ == world_->track_revision();
    world_->changed(SceneKey::track_scene());
    if (good) tracks_seen_ = world_->track_revision();
}

void RoadTools::attach() {
    World* world = frame_ && frame_->world && frame_->terrain ? frame_->world : nullptr;
    if (world != world_) {
        if (world_) world_->set_before_commit({});
        world_ = world;
        if (world_)
            world_->set_before_commit([this] {
                follow();
                if (fences_) fences_->follow();
            });
    }
    const void* route = world_ && world_->active() ? world_->content() : nullptr;
    if (route == route_) return;
    route_ = route;
    draft_.reset();
    grab_.reset();
    memory_ = std::make_shared<const Memory>();
    roads_.clear();
    roads_seen_ = tracks_seen_ = ~0ull;
}

void RoadTools::update(const FillFrame& frame, const bool on) {
    frame_ = &frame;
    attach();
    on_ = on;
    if (!world_ || !world_->active()) return;
    // The step ended by another (the project closed): nothing goes on.
    if (draft_ && !world_->stepping()) {
        draft_.reset();
        frame_->terrain->drop_ground();
    }
    if (!on && draft_) (void)finish();
    if (!on) grab_.reset();
    if (draft_ && draft_->stale) lay_draft(false);
    if (world_->stepping()) return;
    // The platforms that stood before (the project opened, a step undone):
    // where, to know when they move.
    std::shared_ptr<Memory> memory;
    for (const auto& bed : beds())
        if (!memory_->contains(bed.id)) {
            if (!memory) memory = std::make_shared<Memory>(*memory_);
            auto kept = std::make_shared<Kept>();
            kept->key = bed.key();
            memory->emplace(bed.id, std::move(kept));
        }
    if (memory) memory_ = std::move(memory);
}

std::vector<PlatformBed> RoadTools::beds() { return platforms_ ? platforms_->beds() : std::vector<PlatformBed>{}; }

const std::map<scene::ObjectId, RoadTools::Shown>& RoadTools::roads() {
    const auto revision = world_ ? world_->track_revision() : 0;
    if (revision == roads_seen_) return roads_;
    roads_seen_ = revision;
    std::map<scene::ObjectId, Shown> now;
    if (auto* s = track_scene()) {
        const track::RoadScene scene(*s);
        const scene::Transform route;
        for (const auto* object : s->ordered()) {
            const auto* road = object->get<TrackRoad>();
            if (!road) continue;
            const auto key = scene.key(*object);
            auto& shown = now[object->id()];
            if (const auto was = roads_.find(object->id()); was != roads_.end() && was->second.key == key) shown.shape = was->second.shape;
            shown.fields = *road;
            shown.origin = object->transform().position;
            shown.key = key;
            shown.line = RoadLine(*road).moved(object->transform(), route);
        }
    }
    roads_ = std::move(now);
    return roads_;
}

std::optional<double> RoadTools::surface_at(const double x, const double z) {
    auto* s = track_scene();
    if (!s) return std::nullopt;
    std::optional<double> best = platforms_ ? platforms_->surface_at(x, z) : std::nullopt;
    (void)roads();
    for (auto& [id, road] : roads_) {
        if (!road.line.ok()) continue;
        const double half = road.fields.width * 0.5 + road.fields.shoulder;
        const auto foot = road.line.nearest({x, z});
        const auto [from, to] = track::road_extent(road.fields, road.line.length());
        if (foot.distance > half || foot.at < from || foot.at > to) continue;
        const auto* object = s->find(id);
        if (!object) continue;
        if (!road.shape) {
            const track::RoadScene scene(*s);
            road.shape = std::make_shared<const track::RoadShape>(road.fields, RoadLine(road.fields), scene.setting(*object));
        }
        const double y = road.origin.y + road.shape->surface(foot.at, foot.aside);
        if (!best || y > *best) best = y;
    }
    return best;
}

void RoadTools::raise_to_surface(SurfaceHit& at) {
    const auto place = route_metres(at.place);
    const auto surface = surface_at(place.x, place.z);
    if (!surface || *surface < place.y) return;
    at.place.y = *surface;
    // Its slope, where it goes on both ways.
    constexpr double off = 0.4;
    const auto west = surface_at(place.x - off, place.z), east = surface_at(place.x + off, place.z);
    const auto south = surface_at(place.x, place.z - off), north = surface_at(place.x, place.z + off);
    at.normal = west && east && south && north ? glm::vec3(glm::normalize(glm::dvec3{*west - *east, 2.0 * off, *south - *north})) : glm::vec3{0.0f, 1.0f, 0.0f};
}

void RoadTools::raise_to_surface(SurfaceHit& under, const EditCamera& camera) {
    if (!camera.valid || !track_scene() || (roads().empty() && beds().empty())) return;
    // Back along the ray from the ground, while a road or a platform may still be over it.
    constexpr double highest = 6.0;
    const auto eye = route_metres(camera.origin) + glm::dvec3(camera.eye);
    const auto ground = route_metres(under.place);
    const auto way = eye - ground;
    if (way.y <= 0.01) return raise_to_surface(under);
    const double back = (std::min)(1.0, highest / way.y);
    const double plan = std::hypot(way.x, way.z) * back;
    const int steps = std::clamp(static_cast<int>(std::ceil(plan / 0.5)), 1, 400);
    const auto below = [&](const double t) {
        const auto p = ground + way * t;
        const auto surface = surface_at(p.x, p.z);
        return surface && p.y <= *surface;
    };
    for (int i = steps; i >= 0; --i) {
        double inside = back * i / steps;
        if (!below(inside)) continue;
        double outside = (std::min)(back, back * (i + 1) / steps);
        for (int k = 0; k < 12 && outside > inside; ++k) {
            const double middle = (inside + outside) * 0.5;
            (below(middle) ? inside : outside) = middle;
        }
        const auto p = ground + way * inside;
        // The ray meets the road: the place from the ground's one.
        under.place.x += p.x - ground.x;
        under.place.z += p.z - ground.z;
        raise_to_surface(under);
        return;
    }
}

std::optional<ObjectKey> RoadTools::road_under(const glm::dvec3& place) {
    std::optional<ObjectKey> best;
    double nearest = std::numeric_limits<double>::infinity();
    for (const auto& [id, road] : roads()) {
        if (!road.line.ok()) continue;
        const auto foot = road.line.nearest(plan_of(place));
        if (foot.distance > road.fields.width * 0.5 + 0.5 || foot.distance >= nearest) continue;
        // Not a road far under or over it.
        if (std::abs(road.line.height(foot.at) - place.y) > 6.0) continue;
        nearest = foot.distance;
        best = ObjectKey{SceneKey::track_scene(), id};
    }
    return best;
}

RoadTools::Landing RoadTools::land(const glm::dvec3& place, const scene::ObjectId but, const bool magnet, const double reach) {
    Landing out{.place = place};
    if (!magnet) return out;
    double nearest = std::numeric_limits<double>::infinity();
    for (const auto& [id, road] : roads()) {
        if (id == but || !road.line.ok()) continue;
        for (const bool last : {false, true}) {
            const auto end = road.line.at(last ? road.line.length() : 0.0).position;
            const double away = glm::length(plan_of(end) - plan_of(place));
            if (away > (std::max)(reach, road.fields.width * 0.5) || away >= nearest) continue;
            nearest = away;
            out = {Landing::What::end, end, {SceneKey::track_scene(), id}, last};
        }
    }
    if (out.what != Landing::What::free) return out;
    for (const auto& [id, road] : roads()) {
        if (id == but || !road.line.ok()) continue;
        const auto foot = road.line.nearest(plan_of(place));
        if (foot.distance > (std::max)(reach, road.fields.width * 0.5 + 1.0) || foot.distance >= nearest) continue;
        nearest = foot.distance;
        out = {Landing::What::side, road.line.at(foot.at).position, {SceneKey::track_scene(), id}, false};
    }
    return out;
}

std::optional<ObjectKey> RoadTools::chosen() {
    if (!world_ || !world_->active()) return std::nullopt;
    const auto& choice = world_->choice();
    for (auto it = choice.rbegin(); it != choice.rend(); ++it)
        if (it->scene.track)
            if (const auto* object = world_->find(*it); object && track::is_road_object(*object)) return *it;
    return std::nullopt;
}

// ---- Laying ------------------------------------------------------------------

RoadTools::Figures RoadTools::figures(const scene::Object& road, const TrackGround& ground) const {
    Figures out;
    const auto* fields = road.get<TrackRoad>();
    if (!fields) return out;
    const RoadLine line(*fields);
    out.length = line.length();
    out.sharpest = line.sharpest();
    out.fill = ground.fill;
    out.cut = ground.cut;
    out.highest = ground.highest;
    out.deepest = ground.deepest;
    if (fields->levels.size() > 1) {
        const double step = line.length() / static_cast<double>(fields->levels.size() - 1);
        for (std::size_t i = 1; i < fields->levels.size(); ++i) out.steepest = (std::max)(out.steepest, std::abs(fields->levels[i] - fields->levels[i - 1]) / step);
    }
    out.crossings = fields->crossings.size();
    out.joins = fields->joins.size();
    for (const auto& c : fields->crossings)
        if (std::abs(std::sin(line.plan(c.at).heading - c.heading * degrees)) < least_crossing_sine()) ++out.sharp;
    return out;
}

// The draft's points into its road.
void RoadTools::put_points() {
    auto* object = world_->find(draft_->key);
    auto* road = object ? object->get<TrackRoad>() : nullptr;
    if (!road) return;
    auto points = draft_->points;
    if (draft_->moving) {
        const auto at = rounded(*draft_->moving - object->transform().position, 0.01);
        if (draft_->what == Draft::What::drag) {
            if (draft_->point < points.size()) points[draft_->point].place = at;
        } else if (draft_->what == Draft::What::draw) {
            const auto& next_to = draft_->at_start ? points.front() : points.back();
            if (glm::length(plan_of(at) - plan_of(next_to.place)) > nearest_points) points.insert(draft_->at_start ? points.begin() : points.end(), RoadPoint{at, 0.0});
        }
    }
    road->points = std::move(points);
    draft_->stale = true;
}

// The road under the mouse as it will lie, its ground with it: as often as
// it is made quickly.
void RoadTools::lay_draft(const bool now) {
    auto* s = track_scene();
    auto* object = draft_ && s ? s->find(draft_->key.id) : nullptr;
    if (!object) return;
    const auto began = std::chrono::steady_clock::now();
    if (!now && began - laid_at_ < took_ * 2) return;
    draft_->stale = false;
    auto& ground = *frame_->terrain;
    ground.drop_ground();
    RoadGroundWork work(terrain());
    if (const auto it = memory_->find(object->id()); it != memory_->end()) work.take_away(it->second->samples);
    lay_road(*object, *s, tracks(), work.reader());
    const auto made = ground_to_road(*object, *s, tracks(), work.reader(), beds());
    (void)work.put(made);
    ground.try_ground(work.samples());
    figures_ = figures(*object, made);
    road_changed();
    laid_at_ = std::chrono::steady_clock::now();
    took_ = laid_at_ - began;
}

void RoadTools::try_platform(const std::optional<scene::ObjectId> platform) {
    auto* s = track_scene();
    if (!s || !frame_ || !frame_->terrain) return;
    auto& ground = *frame_->terrain;
    ground.drop_ground();
    if (!platform) return;
    const auto all = beds();
    RoadGroundWork work(terrain());
    if (const auto it = memory_->find(*platform); it != memory_->end()) work.take_away(it->second->samples);
    for (const auto& bed : all)
        if (bed.id == *platform) (void)work.put(ground_to_platform(bed, all, *s, tracks(), work.reader()));
    ground.try_ground(work.samples());
}

// The step's end: the roads and the platforms it changed laid, and those
// over or beside what it changed; the ground of those gone as it was
// before them.
void RoadTools::follow() {
    auto* s = track_scene();
    if (!s || !frame_ || !frame_->terrain) return;
    std::set<scene::ObjectId> laid, gone;
    std::set<scene::ObjectId> stood, left; // the platforms: laid, gone
    bool rails = false;
    for (const auto& [key, state] : world_->open_step()) {
        if (!key.scene.track) continue;
        const auto* object = s->find(key.id);
        const bool was = state.find("TrackRoad") != std::string::npos;
        if (object && track::is_platform_body(*object)) {
            stood.insert(key.id);
        } else if (state.find("TrackPlatformBody") != std::string::npos) {
            left.insert(key.id);
        } else if (object && track::is_road_object(*object)) {
            bool same = false;
            if (was) {
                scene::Scene scratch;
                const auto tree = json5::parse(state);
                scene::Registry registry;
                scene::register_scene_components(registry);
                track::register_track_components(registry);
                const auto* before = tree.ok() ? scene::object_from_json5(scratch, *tree.value, registry) : nullptr;
                const auto* road = before ? before->get<TrackRoad>() : nullptr;
                same = road && !road_lies_otherwise(*road, *object->get<TrackRoad>()) && before->transform().position == object->transform().position
                    && before->transform().rotation == object->transform().rotation && before->transform().scale == object->transform().scale;
            }
            if (!same) laid.insert(key.id);
        } else if (was) {
            gone.insert(key.id);
        } else if (object ? track::is_track_object(*object)
                          : state.find("TrackAlignment") != std::string::npos || state.find("TrackPiece") != std::string::npos || state.find("TrackFormula") != std::string::npos) {
            rails = true;
        }
    }
    auto& ground = *frame_->terrain;
    ground.drop_ground();
    if (laid.empty() && gone.empty() && stood.empty() && left.empty() && !rails) return;
    std::vector<scene::Object*> all;
    for (auto* object : s->ordered())
        if (track::is_road_object(*object)) all.push_back(object);
    // The platforms that stand otherwise than they did.
    const auto beds_now = beds();
    std::set<scene::ObjectId> standing;
    for (const auto& bed : beds_now) {
        const auto it = memory_->find(bed.id);
        const bool same = it != memory_->end() && it->second->key == bed.key();
        if (!same && (stood.contains(bed.id) || (rails && it != memory_->end()))) standing.insert(bed.id);
    }
    // Those on no track now stand nowhere.
    for (const auto id : stood)
        if (std::none_of(beds_now.begin(), beds_now.end(), [&](const PlatformBed& bed) { return bed.id == id; })) left.insert(id);
    stood = std::move(standing);

    // Those that now meet something else, and those that lie by another's height.
    for (bool more_of_them = true; more_of_them;) {
        more_of_them = false;
        for (auto* object : all) {
            if (laid.contains(object->id())) continue;
            const auto& joins = object->get<TrackRoad>()->joins;
            const bool by_them = std::any_of(joins.begin(), joins.end(), [&](const auto& join) { return laid.contains(join.road.id) || gone.contains(join.road.id); });
            if (!by_them && !road_stale(*object, *s, tracks(), terrain())) continue;
            laid.insert(object->id());
            more_of_them = true;
        }
    }
    if (laid.empty() && gone.empty() && stood.empty() && left.empty()) return;

    // Who joins whom, then the others' roads before those that join them.
    std::vector<scene::Object*> order;
    for (auto* object : all) {
        if (!laid.contains(object->id())) continue;
        world_->touch({SceneKey::track_scene(), object->id()});
        settle_road(*object);
    }
    for (auto* object : all)
        if (laid.contains(object->id())) join_road(*object, *s);
    std::set<scene::ObjectId> placed;
    const std::function<void(scene::Object&)> put = [&](scene::Object& object) {
        if (!placed.insert(object.id()).second) return;
        for (const auto& join : object.get<TrackRoad>()->joins)
            if (auto* other = laid.contains(join.road.id) ? s->find(join.road.id) : nullptr) put(*other);
        order.push_back(&object);
    };
    for (auto* object : all)
        if (laid.contains(object->id())) put(*object);

    // The ground as it was before them, the last laid taken away first.
    RoadGroundWork work(terrain());
    auto memory = std::make_shared<Memory>(*memory_);
    std::vector<std::pair<std::uint64_t, scene::ObjectId>> were;
    for (const auto* of : {&laid, &gone, &stood, &left})
        for (const auto id : *of)
            if (const auto it = memory->find(id); it != memory->end()) were.emplace_back(it->second->serial, id);
    std::sort(were.rbegin(), were.rend());
    for (const auto& [_, id] : were) {
        work.take_away(memory->at(id)->samples);
        memory->erase(id);
    }
    const scene::Transform route;
    for (auto* object : order) {
        lay_road(*object, *s, tracks(), work.reader());
        const auto made = ground_to_road(*object, *s, tracks(), work.reader(), beds_now);
        auto kept = std::make_shared<Kept>();
        kept->serial = ++serial_;
        kept->samples = work.put(made);
        if (order.size() == 1 || laid.size() == 1) figures_ = figures(*object, made);
        memory->insert_or_assign(object->id(), std::move(kept));
        // No tree on it.
        const auto& fields = *object->get<TrackRoad>();
        const auto line = RoadLine(fields).moved(object->transform(), route);
        if (!line.ok()) continue;
        std::vector<RoutePoint> points;
        const auto [from, to] = track::road_extent(fields, line.length());
        const int parts = (std::max)(1, static_cast<int>(std::ceil((to - from) / 5.0)));
        for (int i = 0; i <= parts; ++i) {
            const auto p = line.plan(from + (to - from) * i / parts).position;
            points.push_back({p.x, p.y});
        }
        (void)field_.clear_along(points, fields.width * 0.5 + fields.shoulder + 0.5);
    }
    for (const auto& bed : beds_now) {
        if (!stood.contains(bed.id)) continue;
        auto kept = std::make_shared<Kept>();
        kept->serial = ++serial_;
        kept->key = bed.key();
        kept->samples = work.put(ground_to_platform(bed, beds_now, *s, tracks(), work.reader()));
        memory->insert_or_assign(bed.id, std::move(kept));
        // As wide as it is there.
        const int parts = (std::max)(1, static_cast<int>(std::ceil((bed.last - bed.first) / 5.0)));
        for (int i = 0; i < parts; ++i) {
            std::array<RoutePoint, 2> points;
            double wide = 0.0;
            for (int k = 0; k < 2; ++k) {
                const auto place = bed.line->at(bed.first + (bed.last - bed.first) * (i + k) / parts);
                points[static_cast<std::size_t>(k)] = {place.edge.x + place.back.x * place.width * 0.5, place.edge.z + place.back.y * place.width * 0.5};
                wide = (std::max)(wide, place.width);
            }
            (void)field_.clear_along(points, wide * 0.5 + 0.5);
        }
    }
    if (!laid.empty() || !gone.empty()) road_changed();
    ground.try_ground(work.samples());
    (void)ground.keep_ground([this](const ObjectKey& key, const RoutePoint&) { return !world_->why_fixed(key).empty(); });
    const std::shared_ptr<const Memory> was = memory_, now = std::move(memory);
    std::size_t bytes = 0;
    for (const auto& [id, kept] : *now)
        if (const auto it = was->find(id); it == was->end() || it->second != kept) bytes += kept->samples.size() * sizeof(RoadGroundSample);
    world_->add_to_step([this, was] { memory_ = was; }, [this, now] { memory_ = now; }, bytes);
    memory_ = now;
}

// ---- The work -------------------------------------------------------------------

std::optional<ObjectKey> RoadTools::draw(const std::span<const glm::dvec3> points, const RoadFields& settings, const std::string& name, std::string& error) {
    if (!track_scene()) {
        error = tr("The live world is off: open the project whose built route the game shows.");
        return std::nullopt;
    }
    if (world_->stepping()) {
        error = tr("a gesture is under way in the editor: try again");
        return std::nullopt;
    }
    if (points.size() < 2) {
        error = tr("A road needs two points.");
        return std::nullopt;
    }
    const auto was = std::exchange(next, settings);
    bool ok = begin(points.front());
    if (ok) {
        const auto key = draft_->key;
        for (std::size_t i = 1; i < points.size(); ++i) add_point(points[i]);
        if (!name.empty())
            if (auto* object = world_->find(key)) object->name = name;
        ok = finish();
        next = was;
        if (ok) return key;
    }
    next = was;
    error = tr("Too short for a road.");
    return std::nullopt;
}

std::string RoadTools::change(const ObjectKey& key, const std::function<void(RoadFields&)>& change, const std::string& step) {
    auto* object = world_ && key.scene.track ? world_->find(key) : nullptr;
    auto* road = object ? object->get<TrackRoad>() : nullptr;
    if (!road) return tr("Not a road.");
    if (world_->stepping()) return tr("a gesture is under way in the editor: try again");
    if (const auto why = world_->why_fixed(key); !why.empty()) return why;
    world_->touch(key);
    RoadFields fields = *road;
    change(fields);
    if (places(fields.points) < 2) {
        world_->cancel();
        return tr("A road needs two points.");
    }
    *road = fields;
    road_changed();
    world_->commit(step);
    return {};
}

std::string RoadTools::lay_again(const ObjectKey& key) {
    // Its heights forgotten: that is a change.
    return change(key, [](RoadFields& road) { road.levels.clear(); }, tr("Lay a road again"));
}

bool RoadTools::begin(const glm::dvec3& place, const bool magnet) {
    auto* s = track_scene();
    if (!s || draft_ || world_->stepping()) return false;
    result_.clear();
    const auto landing = land(place, 0, magnet, metres_per_pixel_ * 14.0);
    Draft draft;
    if (landing.what == Landing::What::end && world_->why_fixed(landing.road).empty()) {
        // That road goes on.
        auto* object = world_->find(landing.road);
        draft.key = landing.road;
        draft.at_start = !landing.last;
        world_->touch(landing.road);
        settle_road(*object);
        draft.points = object->get<TrackRoad>()->points;
        draft.step = tr("Continue a road");
    } else {
        std::set<std::string> names;
        for (const auto* object : s->ordered())
            if (track::is_road_object(*object)) names.insert(object->name);
        std::string name;
        for (std::size_t n = names.size() + 1; name.empty(); ++n)
            if (auto numbered = trf("Road %zu", n); !names.contains(numbered)) name = std::move(numbered);
        const auto key = world_->make_object(SceneKey::track_scene(), name);
        auto* object = key ? world_->find(*key) : nullptr;
        if (!object) return false;
        object->transform().position = {std::round(landing.place.x), rounded(landing.place.y, 0.1), std::round(landing.place.z)};
        object->add<TrackRoad>() = road_settings(next);
        draft.key = *key;
        draft.made = true;
        draft.points = {{rounded(landing.place - object->transform().position, 0.01), 0.0}};
        draft.step = tr("Draw a road");
    }
    draft_ = std::move(draft);
    world_->hold_step([this] { (void)finish(); });
    put_points();
    figures_ = {};
    road_changed();
    return true;
}

void RoadTools::move_to(const glm::dvec3& place, const bool magnet) {
    if (!draft_) return;
    const auto landing = land(place, draft_->key.id, magnet, metres_per_pixel_ * 14.0);
    if (draft_->moving && glm::length(*draft_->moving - landing.place) < 0.05) return;
    draft_->moving = landing.place;
    draft_->onto.reset();
    if (landing.what == Landing::What::end) draft_->onto = std::pair{landing.road, landing.last};
    put_points();
}

void RoadTools::add_point(const glm::dvec3& place, const bool magnet) {
    if (!drawing()) return;
    move_to(place, magnet);
    const auto* object = world_->find(draft_->key);
    if (!object || !draft_->moving) return;
    const auto at = rounded(*draft_->moving - object->transform().position, 0.01);
    auto& points = draft_->points;
    if (glm::length(plan_of(at) - plan_of((draft_->at_start ? points.front() : points.back()).place)) <= nearest_points) return;
    points.insert(draft_->at_start ? points.begin() : points.end(), RoadPoint{at, 0.0});
    put_points();
}

bool RoadTools::finish() {
    if (!draft_ || !world_) return false;
    auto draft = std::move(*draft_);
    draft_.reset();
    auto* object = world_->find(draft.key);
    auto* road = object ? object->get<TrackRoad>() : nullptr;
    const auto give_up = [&] {
        frame_->terrain->drop_ground();
        world_->cancel();
        return false;
    };
    if (!road) return give_up();
    if (draft.what == Draft::What::draw) road->points = draft.points;
    if (places(road->points) < 2) return give_up();
    // At another road's end, both alike: one road.
    if (draft.onto && draft.what != Draft::What::set && draft.onto->first != draft.key) {
        const auto [other_key, last] = *draft.onto;
        auto* other = world_->find(other_key);
        const auto* theirs = other ? other->get<TrackRoad>() : nullptr;
        const bool at_start = draft.what == Draft::What::draw ? draft.at_start : draft.point == 0;
        const bool an_end = draft.what == Draft::What::draw || draft.point == 0 || draft.point + 1 == road->points.size();
        const auto end = theirs && !theirs->points.empty()
                           ? other->transform().position + (last ? theirs->points.back() : theirs->points.front()).place - object->transform().position
                           : glm::dvec3{1e9};
        const auto mine = (at_start ? road->points.front() : road->points.back()).place;
        if (theirs && an_end && same_look(*road, *theirs) && world_->why_fixed(other_key).empty() && glm::length(plan_of(end) - plan_of(mine)) < 1.0) {
            auto more_points = theirs->points;
            for (auto& p : more_points) p.place = rounded(p.place + other->transform().position - object->transform().position, 0.01);
            if (last != at_start) std::reverse(more_points.begin(), more_points.end());
            // (Now: mine then theirs, or theirs then mine.)
            if (at_start) road->points.insert(road->points.begin(), more_points.begin(), more_points.end() - 1);
            else road->points.insert(road->points.end(), more_points.begin() + 1, more_points.end());
            world_->drop(other_key);
        }
    }
    road_changed();
    world_->commit(draft.step);
    if (!world_->find(draft.key)) return false;
    const ObjectKey keys[]{draft.key};
    world_->choose(keys);
    return true;
}

void RoadTools::drop() {
    if (!draft_) return;
    draft_.reset();
    frame_->terrain->drop_ground();
    world_->cancel();
}

bool RoadTools::grab_point(const ObjectKey& key, const std::size_t point) {
    auto* object = world_ && key.scene.track ? world_->find(key) : nullptr;
    const auto* road = object ? object->get<TrackRoad>() : nullptr;
    if (!road || draft_ || world_->stepping() || point >= road->points.size()) return false;
    if (const auto why = world_->why_fixed(key); !why.empty()) {
        result_ = why;
        return false;
    }
    world_->touch(key);
    settle_road(*object);
    draft_ = Draft{.key = key, .what = Draft::What::drag, .points = road->points, .point = point, .step = tr("Move a road's point")};
    world_->hold_step([this] { (void)finish(); });
    return true;
}

std::optional<std::size_t> RoadTools::insert_point(const ObjectKey& key, const glm::dvec3& place) {
    auto* object = world_ && key.scene.track ? world_->find(key) : nullptr;
    const auto* road = object ? object->get<TrackRoad>() : nullptr;
    if (!road || draft_ || world_->stepping() || !world_->why_fixed(key).empty()) return std::nullopt;
    world_->touch(key);
    settle_road(*object);
    const RoadLine line(*road);
    const auto foot = line.nearest(plan_of(place - object->transform().position));
    std::size_t before = 1;
    while (before + 1 < road->points.size() && line.corners()[before].at < foot.at) ++before;
    auto points = road->points;
    points.insert(points.begin() + static_cast<std::ptrdiff_t>(before), RoadPoint{rounded(line.at(foot.at).position, 0.01), 0.0});
    draft_ = Draft{.key = key, .what = Draft::What::drag, .points = std::move(points), .point = before, .step = tr("Add a road's point")};
    world_->hold_step([this] { (void)finish(); });
    return before;
}

std::string RoadTools::remove_point(const ObjectKey& key, const std::size_t point) {
    return change(
        key,
        [&](RoadFields& road) {
            if (point < road.points.size()) road.points.erase(road.points.begin() + static_cast<std::ptrdiff_t>(point));
        },
        tr("Remove a road's point"));
}

std::vector<std::size_t> RoadTools::bare_crossings(const RoadFields& road, const glm::dvec3& origin) {
    std::vector<std::size_t> out;
    const auto* s = track_scene();
    if (!s) return out;
    std::vector<std::pair<const track::TrackLevelCrossing*, glm::dvec3>> there;
    for (const auto* object : s->ordered())
        if (const auto* c = object->get<track::TrackLevelCrossing>()) there.emplace_back(c, object->transform().position);
    for (std::size_t i = 0; i < road.crossings.size(); ++i) {
        const auto& c = road.crossings[i];
        const bool has = std::any_of(there.begin(), there.end(), [&](const auto& one) {
            if (glm::length(plan_of(one.second) - plan_of(origin + c.place)) < (std::max)(road.width, 8.0)) return true;
            return std::any_of(one.first->items.begin(), one.first->items.end(), [&](const track::LevelCrossingItem& item) {
                return item.track.id == c.track.id && item.path == c.path && std::abs(item.distance - c.distance) < (std::max)(road.width, 10.0);
            });
        });
        if (!has) out.push_back(i);
    }
    return out;
}

std::string RoadTools::place_crossings(const ObjectKey& key) {
    const auto* object = world_ && key.scene.track ? world_->find(key) : nullptr;
    const auto* road = object ? object->get<TrackRoad>() : nullptr;
    if (!road) return tr("Not a road.");
    auto* objects = frame_ ? frame_->track_objects : nullptr;
    if (!objects) return tr("Not a road.");
    auto model = objects->crossing_model;
    if (model.empty() && !objects->crossing_templates().empty()) model = objects->crossing_templates().front().model;
    if (model.empty()) return tr("Choose the crossing's model in the Track objects tool.");
    const auto bare = bare_crossings(*road, object->transform().position);
    const auto crossings = road->crossings;
    const auto origin = object->transform().position;
    for (std::size_t i = 0; i < bare.size();) {
        // Tracks side by side: one crossing for them all.
        std::size_t last = i;
        while (last + 1 < bare.size() && crossings[bare[last + 1]].at - crossings[bare[last]].at < 12.0) ++last;
        const auto& middle = crossings[bare[(i + last) / 2]];
        double abreast = 0.0;
        for (std::size_t k = i; k <= last; ++k) abreast = (std::max)(abreast, glm::length(crossings[bare[k]].place - middle.place));
        const auto found = track::nearest_track_place(tracks(), origin + middle.place, 2.0);
        if (!found) return tr("No track there.");
        std::string error;
        if (!objects->place_crossing(model, {.at = *found, .sideways = 0.0}, abreast > 0.0 ? abreast + 1.0 : 0.0, {}, error)) return error;
        i = last + 1;
    }
    const ObjectKey keys[]{key};
    world_->choose(keys);
    return {};
}

// ---- The picture ------------------------------------------------------------------

std::optional<ImVec2> RoadTools::on_screen(const glm::dvec3& route, const ImVec2 pos, const ImVec2 size) const {
    const auto& camera = frame_->frame->edit_camera;
    const glm::vec3 p(route - route_metres(camera.origin));
    const glm::mat4 projection = glm::perspective(camera.fov, camera.aspect, 0.05f, 10000.0f);
    const glm::vec4 clip = projection * camera.view * glm::vec4(p, 1.0f);
    if (clip.w <= 0.05f) return std::nullopt;
    const float x = clip.x / clip.w, y = clip.y / clip.w;
    if (std::abs(x) > 6.0f || std::abs(y) > 6.0f) return std::nullopt;
    return ImVec2{pos.x + (x + 1.0f) * 0.5f * size.x, pos.y + (1.0f - y) * 0.5f * size.y};
}

// A road's outline.
void RoadTools::draw_road(ImDrawList* list, const Shown& road, const ImU32 colour, const float width, const ImVec2 pos, const ImVec2 size) const {
    if (!road.line.ok()) return;
    const auto& camera = frame_->frame->edit_camera;
    const auto eye = route_metres(camera.origin) + glm::dvec3(camera.eye);
    const double half = road.fields.width * 0.5;
    const int parts = std::clamp(static_cast<int>(std::ceil(road.line.length() / 4.0)), 1, 4000);
    for (const double side : {-1.0, 1.0}) {
        std::optional<ImVec2> before;
        for (int i = 0; i <= parts; ++i) {
            const auto pose = road.line.at(road.line.length() * i / parts);
            const auto off = track::right(pose.heading) * (half * side);
            const auto at = pose.position + glm::dvec3{off.x, 0.03, off.y};
            const auto p = glm::length(at - eye) < farthest_drawn ? on_screen(at, pos, size) : std::nullopt;
            if (p && before) list->AddLine(*before, *p, colour, width);
            before = p;
        }
    }
}

void RoadTools::draw_chosen(const ImVec2 pos, const ImVec2 size) {
    if (!frame_ || !track_scene()) return;
    const auto held = on_ ? chosen() : std::nullopt;
    for (const auto& key : world_->choice()) {
        if (!key.scene.track || (held && *held == key)) continue;
        if (const auto it = roads().find(key.id); it != roads_.end()) draw_road(ImGui::GetWindowDrawList(), it->second, colour_road, 2.0f, pos, size);
    }
}

void RoadTools::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered, const std::optional<glm::dvec3>& cursor) {
    has_mouse_ = false;
    line_.clear();
    if (!frame_ || !frame_->frame || !frame_->frame->edit_camera.valid || !track_scene() || size.x < 1.0f || size.y < 1.0f) return;
    const auto& io = ImGui::GetIO();
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
    const auto& camera = frame_->frame->edit_camera;
    if (cursor) {
        const auto eye = route_metres(camera.origin) + glm::dvec3(camera.eye);
        metres_per_pixel_ = glm::length(*cursor - eye) * 2.0 * std::tan(camera.fov * 0.5) / size.y;
    }
    const bool magnet = !io.KeyCtrl;
    const float dot = (std::max)(5.0f, ImGui::GetFontSize() * 0.36f);
    const auto handle = [&](const ImVec2 at, const bool lit) {
        const float r = lit ? dot * 1.35f : dot;
        list->AddCircleFilled(at, r + 1.5f, colour_edge);
        list->AddCircleFilled(at, r, lit ? colour_new : IM_COL32(255, 255, 255, 255));
        list->AddCircle(at, r, colour_road, 0, 2.0f);
    };
    const auto figures_text = [&] {
        std::string text = length_words(figures_.length);
        if (std::isfinite(figures_.sharpest) && figures_.sharpest > 0.0) text += ", " + trf("least radius %.0f m", figures_.sharpest);
        if (figures_.crossings > 0) text += "\n" + trf("Track crossings: %zu", figures_.crossings);
        if (figures_.joins > 0) text += "\n" + trf("Junctions: %zu", figures_.joins);
        if (figures_.sharp > 0) text += "\n" + std::string(tr("Too sharp an angle with the track"));
        return text;
    };

    // Something under way.
    if (draft_) {
        has_mouse_ = hovered;
        const auto* object = world_->find(draft_->key);
        const auto origin = object ? object->transform().position : glm::dvec3{0.0};
        const bool dragging = draft_->what == Draft::What::drag;
        if (cursor && draft_->what != Draft::What::set) move_to(*cursor, magnet);
        const auto surface = [&](const RoadPoint& p) { return origin + p.place; };
        for (std::size_t i = 0; i < draft_->points.size(); ++i)
            if (const auto p = on_screen(dragging && i == draft_->point && draft_->moving ? *draft_->moving : surface(draft_->points[i]), pos, size)) handle(*p, dragging && i == draft_->point);
        if (cursor && draft_->moving && draft_->what != Draft::What::set) {
            const auto landing = land(*cursor, draft_->key.id, magnet, metres_per_pixel_ * 14.0);
            if (const auto p = on_screen(*draft_->moving, pos, size)) {
                if (!dragging) handle(*p, true);
                if (landing.what != Landing::What::free) list->AddCircle(*p, dot * 2.4f, colour_landed, 0, 3.0f);
            }
            auto text = figures_text();
            if (landing.what == Landing::What::end) text += "\n" + std::string(tr("Joined to that road's end"));
            else if (landing.what == Landing::What::side) text += "\n" + std::string(tr("A junction with that road"));
            label_at(list, io.MousePos, text);
        }
        line_ = dragging ? tr("Let go to keep it there; Esc puts it back.") : tr("Click adds a point; Enter or a double click ends; Backspace takes one back.");
        list->PopClipRect();
        if (dragging) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) (void)finish();
            return;
        }
        if (draft_->what == Draft::What::set || !hovered || io.KeyAlt || !cursor) return;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) (void)finish();
        else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) add_point(*cursor, magnet);
        return;
    }

    // The chosen road's points; what the mouse is over.
    const auto active = chosen();
    const auto& all = roads();
    std::optional<std::size_t> over;
    if (active)
        if (const auto it = all.find(active->id); it != all.end()) {
            const auto& road = it->second;
            draw_road(list, road, colour_road, 2.5f, pos, size);
            const auto& points = road.fields.points;
            const auto& corners = road.line.corners();
            const auto place = [&](const std::size_t i) {
                auto p = road.origin + points[i].place;
                if (i < corners.size()) p.y = road.line.height(corners[i].at);
                return p;
            };
            float nearest = grab_pixels;
            for (std::size_t i = 0; i < points.size(); ++i) {
                const auto p = on_screen(place(i), pos, size);
                if (i > 0)
                    if (const auto q = on_screen(place(i - 1), pos, size); p && q) list->AddLine(*q, *p, colour_leg, 1.0f);
                if (p && hovered && apart(*p, io.MousePos) < nearest + dot) nearest = apart(*p, io.MousePos) - dot, over = i;
            }
            for (std::size_t i = 0; i < points.size(); ++i)
                if (const auto p = on_screen(place(i), pos, size)) handle(*p, over == i);
        }
    std::optional<ObjectKey> under;
    if (cursor && hovered && !over) under = road_under(*cursor);
    if (under && (!active || !(*under == *active)))
        if (const auto it = all.find(under->id); it != all.end()) draw_road(list, it->second, colour_hover, 2.0f, pos, size);
    const auto landing = cursor && hovered && !over ? land(*cursor, 0, magnet, metres_per_pixel_ * 14.0) : Landing{};
    const bool own = active && under && *under == *active;
    if (landing.what == Landing::What::end)
        if (const auto p = on_screen(landing.place, pos, size)) list->AddCircle(*p, dot * 2.4f, colour_landed, 0, 3.0f);
    if (own && landing.what != Landing::What::end)
        if (const auto it = all.find(active->id); it != all.end())
            if (const auto p = on_screen(it->second.line.at(it->second.line.nearest(plan_of(*cursor)).at).position, pos, size)) list->AddCircle(*p, dot, IM_COL32(255, 255, 255, 220), 0, 2.0f);
    list->PopClipRect();

    if (over) line_ = tr("Drag the point; Backspace takes it away; a click on an end goes on from it.");
    else if (landing.what == Landing::What::end) line_ = tr("Click: this road goes on from its end.");
    else if (own) line_ = tr("Drag to bend it here; a click begins a side road.");
    else if (under) line_ = tr("Click chooses this road.");
    else line_ = result_.empty() ? std::string(tr("Click where the road begins.")) : result_;

    // Held: a point, or the road between two.
    if (grab_) {
        has_mouse_ = true;
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (apart(io.MousePos, grab_->from) < drag_pixels || !active) return;
            const auto held = *grab_;
            grab_.reset();
            if (held.point) (void)grab_point(*active, *held.point);
            else (void)insert_point(*active, held.place);
            return;
        }
        const auto held = *grab_;
        grab_.reset();
        // A click: on an end, or on the road's side.
        const auto it = active ? all.find(active->id) : all.end();
        if (it == all.end()) return;
        const auto last = it->second.fields.points.size() - 1;
        if (held.point && *held.point != 0 && *held.point != last) return;
        (void)begin(held.point ? it->second.line.at(*held.point == 0 ? 0.0 : it->second.line.length()).position : held.place, magnet || !held.point);
        return;
    }
    if (!hovered || io.KeyAlt || !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return;
    if (over) {
        grab_ = Grab{.point = over, .from = io.MousePos};
        has_mouse_ = true;
        return;
    }
    if (!cursor) return;
    has_mouse_ = true;
    if (landing.what == Landing::What::end) (void)begin(*cursor, magnet);
    else if (own) grab_ = Grab{.place = *cursor, .from = io.MousePos};
    else if (under) world_->choose(std::span(&*under, 1));
    else (void)begin(*cursor, magnet);
}

bool RoadTools::take_material(const ImVec2 pos, const ImVec2 size, const std::optional<glm::dvec3>& cursor) {
    if (!world_ || !world_->active() || !cursor || world_->stepping() || size.x < 1.0f) return false;
    const auto* dragged = ImGui::GetDragDropPayload();
    if (!dragged || !dragged->IsDataType(material_payload)) return false;
    const auto under = road_under(*cursor);
    if (!under) return false;
    bool taken = false;
    if (ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload(material_payload, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
            taken = true;
            const auto& all = roads();
            auto* list = ImGui::GetWindowDrawList();
            list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
            if (const auto it = all.find(under->id); it != all.end()) draw_road(list, it->second, colour_new, 3.0f, pos, size);
            list->PopClipRect();
            if (payload->IsDelivery()) {
                const std::string source(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
                result_ = change(*under, [&](RoadFields& road) { road.material.path = source; }, tr("A road's material"));
                world_->choose(std::span(&*under, 1));
            }
        }
        ImGui::EndDragDropTarget();
    }
    return taken;
}

void RoadTools::shortcuts() {
    if (!world_ || !world_->active()) return;
    if (drawing()) {
        if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) (void)finish();
        else if (ImGui::IsKeyPressed(ImGuiKey_Backspace, false) || ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) {
            auto& points = draft_->points;
            const auto was = draft_->made ? std::size_t{0} : std::size_t{1};
            if (points.size() > 1 + was) {
                points.erase(draft_->at_start ? points.begin() : points.end() - 1);
                put_points();
            } else {
                drop();
            }
        }
        return;
    }
    if (draft_ || !ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) return;
    // The point under the mouse.
    const auto active = chosen();
    const auto view = ui::game_view();
    if (!active || view.size.x <= 0.0f) return;
    const auto it = roads().find(active->id);
    if (it == roads_.end()) return;
    const auto& road = it->second;
    const auto mouse = ImGui::GetIO().MousePos;
    std::optional<std::size_t> over;
    float nearest = grab_pixels * 2.0f;
    for (std::size_t i = 0; i < road.fields.points.size(); ++i) {
        auto place = road.origin + road.fields.points[i].place;
        if (i < road.line.corners().size()) place.y = road.line.height(road.line.corners()[i].at);
        if (const auto p = on_screen(place, view.pos, view.size); p && apart(*p, mouse) < nearest) nearest = apart(*p, mouse), over = i;
    }
    if (over) result_ = remove_point(*active, *over);
}

bool RoadTools::escape() {
    if (grab_) {
        grab_.reset();
        return true;
    }
    if (!draft_) return false;
    drop();
    result_ = tr("Not kept (Esc).");
    return true;
}

// ---- The window ------------------------------------------------------------------

// The form's main rows, then "More"; true when something was changed.
bool RoadTools::settings_ui(RoadFields& s) {
    bool changed = false;
    const char* surfaces[] = {tr("Asphalt"), tr("Slabs"), tr("Gravel"), tr("Dirt")};
    int surface = static_cast<int>(s.surface);
    ui::wrapped_text(tr("Surface"));
    if (choice_buttons(surfaces, 4, surface)) {
        s.surface = static_cast<RoadSurface>(surface);
        changed = true;
    }
    changed |= float_row(tr("Width"), "##road_width", s.width, static_cast<float>(track::road_width_least), 15.0f, tr("%.1f m"));
    if (marked(s.surface)) {
        const char* markings[] = {tr("No lines"), tr("Middle line"), tr("All lines")};
        int marking = static_cast<int>(s.marking);
        ui::wrapped_text(tr("Marking"));
        if (choice_buttons(markings, 3, marking)) {
            s.marking = static_cast<RoadMarking>(marking);
            changed = true;
        }
    }
    changed |= float_row(tr("Shoulder"), "##road_shoulder", s.shoulder, 0.0f, 3.0f, tr("%.1f m"));
    ImGui::Spacing();
    ImGui::SetNextItemOpen(more, ImGuiCond_Once);
    more = ImGui::CollapsingHeader(tr("More##road"));
    if (more) {
        // Its own material: dropped here, or on the road.
        const std::string material = s.material.path.empty() ? std::string(tr("Its own material: drag one here")) : file_name(s.material.path);
        const float full = ImGui::GetContentRegionAvail().x;
        const char* remove = tr("Remove##road_material");
        const float remove_width = s.material.path.empty() ? 0.0f : ImGui::CalcTextSize(remove, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;
        if (ImGui::BeginChild("##road_material", {(std::max)(80.0f, full - remove_width), ImGui::GetFrameHeight() * 1.6f}, ImGuiChildFlags_Borders)) ui::wrapped_text(material.c_str());
        ImGui::EndChild();
        if (ImGui::BeginDragDropTarget()) {
            if (const auto* payload = ImGui::AcceptDragDropPayload(material_payload)) {
                s.material.path.assign(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
                changed = true;
            }
            ImGui::EndDragDropTarget();
        }
        if (!s.material.path.empty()) {
            ImGui::SameLine();
            if (ImGui::Button(remove)) {
                s.material.path.clear();
                changed = true;
            }
            changed |= float_row(tr("Its picture covers"), "##road_material_size", s.material_size, 0.5f, 20.0f, tr("%.1f m"), true);
        }
        changed |= float_row(tr("Smooths out hills shorter than"), "##road_smooth", s.smooth, 0.0f, 300.0f, tr("%.0f m"));
        changed |= float_row(tr("Steepest climb"), "##road_steepest", s.steepest, 10.0f, 200.0f, "%.0f\xE2\x80\xB0");
        changed |= float_row(tr("Rounding at a junction"), "##road_join", s.join_radius, 1.0f, 25.0f, tr("%.0f m"));
    }
    return changed;
}

void RoadTools::draw_ui() {
    if (!track_scene()) {
        ui::wrapped_hint(tr("The route has no track scene."));
        return;
    }
    const auto key = drawing() ? std::optional(draft_->key) : draft_ ? std::optional(draft_->key) : chosen();
    auto* object = key ? world_->find(*key) : nullptr;
    auto* road = object ? object->get<TrackRoad>() : nullptr;
    if (road) ui::wrapped_text(object->name.c_str());
    else ui::wrapped_hint(tr("The next road:"));
    RoadFields settings = road ? road_settings(*road) : next;
    const bool changed = settings_ui(settings);
    if (changed && !road) next = settings;
    if (changed && road) {
        // The next road like this one.
        next = settings;
        if (!draft_ && world_->why_fixed(*key).empty() && !world_->stepping()) {
            world_->touch(*key);
            settle_road(*object);
            draft_ = Draft{.key = *key, .what = Draft::What::set, .points = road->points, .step = tr("Change a road")};
            world_->hold_step([this] { (void)finish(); });
        }
        if (draft_ && draft_->key == *key) {
            RoadFields fields = *road;
            put_settings(fields, settings);
            const bool lies = road_lies_otherwise(*road, fields);
            *road = fields;
            if (lies) draft_->stale = true;
            else road_changed();
        }
    }
    // A slider let go: the step ends.
    if (draft_ && draft_->what == Draft::What::set && !changed && !ImGui::IsAnyItemActive()) (void)finish();
    ImGui::Separator();

    if (!on_) {
        if (!result_.empty()) ui::wrapped_text(result_.c_str());
        return;
    }
    if (drawing()) {
        if (figures_.length > 0.0) ui::wrapped_text(length_words(figures_.length).c_str());
        if (ImGui::Button(tr("Done (Enter)##road"))) (void)finish();
        const char* back = tr("Drop (Esc)##road");
        ui::same_line_for(back);
        if (ImGui::Button(back)) drop();
        return;
    }
    if (road && key) {
        const RoadLine line(*road);
        ui::wrapped_text(length_words(line.length()).c_str());
        if (!road->crossings.empty()) {
            ui::wrapped_text(trf("Track crossings: %zu", road->crossings.size()).c_str());
            const auto bare = bare_crossings(*road, object->transform().position);
            if (!bare.empty() && ui::wrapped_button(tr("Place the crossing's barriers"))) result_ = place_crossings(*key);
        }
        if (ui::wrapped_button(tr("Lay on the ground again"))) result_ = lay_again(*key);
    } else {
        ui::wrapped_hint(tr("Click the road's points on the ground."));
    }
    if (!result_.empty()) ui::wrapped_text(result_.c_str());
}

json5::Value RoadTools::settings_json() const {
    auto value = road_settings_value(next);
    mcp::set_member(value, "more", mcp::boolean_value(more));
    return value;
}

void RoadTools::load_settings(const json5::Value& value) {
    if (!value.is_object()) return;
    next = road_settings_from(value, next);
    more = bool_of(value.find("more"), more);
}

// ---- MCP ----------------------------------------------------------------------------

json5::Value RoadTools::describe(const ObjectKey& key, const bool details) {
    const auto* object = world_->find(key);
    const auto* road = object ? object->get<TrackRoad>() : nullptr;
    if (!road) return mcp::null_value();
    const RoadLine line(*road);
    const auto& origin = object->transform().position;
    auto out = mcp::object_value({{"id", mcp::number_value(static_cast<double>(key.id))},
                                  {"name", mcp::string_value(object->name)},
                                  {"length", mcp::number_value(rounded(line.length(), 0.01))},
                                  {"settings", road_settings_value(*road)}});
    std::vector<json5::Value> points, crossings, joins;
    for (const auto& p : road->points) {
        auto value = place_value(origin + p.place);
        if (p.radius > 0.0) mcp::set_member(value, "radius", mcp::number_value(p.radius));
        points.push_back(std::move(value));
    }
    mcp::set_member(out, "points", mcp::array_value(std::move(points)));
    const auto bare = bare_crossings(*road, origin);
    for (std::size_t i = 0; i < road->crossings.size(); ++i) {
        const auto& c = road->crossings[i];
        const double angle = std::asin((std::min)(1.0, std::abs(std::sin(line.plan(c.at).heading - c.heading * degrees)))) / degrees;
        crossings.push_back(mcp::object_value({{"track", mcp::number_value(static_cast<double>(c.track.id))},
                                               {"at", mcp::number_value(c.at)},
                                               {"angle", mcp::number_value(rounded(angle, 0.1))},
                                               {"deck", mcp::boolean_value(angle >= track::road_crossing_angle)},
                                               {"crossing_object", mcp::boolean_value(std::find(bare.begin(), bare.end(), i) == bare.end())}}));
    }
    mcp::set_member(out, "crossings", mcp::array_value(std::move(crossings)));
    for (const auto& j : road->joins)
        joins.push_back(mcp::object_value({{"road", mcp::number_value(static_cast<double>(j.road.id))},
                                           {"kind", mcp::string_value(j.kind == track::RoadJoinKind::start ? "start" : j.kind == track::RoadJoinKind::end ? "end" : "across")},
                                           {"at", mcp::number_value(j.at)}}));
    mcp::set_member(out, "joins", mcp::array_value(std::move(joins)));
    if (details) {
        std::vector<json5::Value> levels;
        for (const auto level : road->levels) levels.push_back(mcp::number_value(rounded(origin.y + level, 0.001)));
        mcp::set_member(out, "heights", mcp::array_value(std::move(levels)));
    }
    return out;
}

void RoadTools::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto off = [this](const bool drawing_too = false) -> std::optional<mcp::ToolResult> {
        if (!world_ || !world_->active()) return mcp::text_result("the live world is off: open the project whose built route the game shows", true);
        if (!track_scene()) return mcp::text_result("the route has no track scene", true);
        if (world_->stepping() && !(drawing_too && drawing())) return mcp::text_result("a gesture is under way in the editor: try again", true);
        return std::nullopt;
    };
    const auto points_of = [this](const json5::Value& args, std::string& why) {
        std::vector<glm::dvec3> out;
        const auto* points = args.find("points");
        if (points && points->is_array())
            for (const auto& item : points->items)
                if (auto p = place_from(item)) {
                    // On the ground, as the mouse has them.
                    if (const auto level = frame_->terrain ? frame_->terrain->tiles().height({p->x, p->z}) : std::nullopt) p->y = *level;
                    out.push_back(*p);
                } else why = "points: each {tile_x, tile_z, x, z}, on the map";
        return out;
    };
    const auto with_settings = [](std::vector<std::pair<std::string, json5::Value>> properties) {
        const auto& typed = mcp::typed_schema;
        for (auto& p : std::vector<std::pair<std::string, json5::Value>>{
                 {"surface", typed("string", "asphalt, slabs, gravel or dirt.")},
                 {"width", typed("number", "The carriageway, m (2.5..30).")},
                 {"marking", typed("string", "White lines: none, centre or full (asphalt and slabs).")},
                 {"shoulder", typed("number", "Each side, m (0..5).")},
                 {"material", typed("string", "Its own material from Content/ (\"Materials/x.material.json5\"); \"\": the surface's.")},
                 {"material_size", typed("number", "Metres the material's picture covers.")},
                 {"smooth", typed("number", "The ground's waves shorter than this are smoothed out, m.")},
                 {"steepest", typed("number", "The steepest climb, per mille.")},
                 {"join_radius", typed("number", "The rounding where it meets another road, m.")}})
            properties.push_back(std::move(p));
        return properties;
    };
    // Each call one step, "MCP: ...".
    const auto step = [this](const std::function<mcp::ToolResult()>& work) {
        world_->set_step_prefix("MCP: ");
        auto result = work();
        world_->set_step_prefix({});
        return result;
    };

    endpoint.add_tool({
        .name = "road_list",
        .title = "The roads",
        .description = "The track scene's roads (docs/editor.md, \"Roads\"): each its id, name, length, settings, points, the tracks it "
                       "crosses (whether there is a deck and a level crossing's object there) and the roads it joins. With id: that road "
                       "alone, its heights along it too.",
        .input_schema = object_schema({{"id", typed_schema("integer", "One road.")}}, {}),
        .call =
            [this, off](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off(true)) return reply(std::move(*refused));
                std::vector<json5::Value> out;
                if (const auto* id = args.find("id"); id && id->is_number()) {
                    const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(id->number)};
                    if (!world_->find(key) || !track::is_road_object(*world_->find(key))) return reply(mcp::text_result("no such road", true));
                    out.push_back(describe(key, true));
                } else {
                    for (const auto* object : track_scene()->ordered())
                        if (track::is_road_object(*object)) out.push_back(describe({SceneKey::track_scene(), object->id()}, false));
                }
                reply(mcp::text_result(json5::write(mcp::object_value({{"roads", mcp::array_value(std::move(out))}}), {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "road_draw",
        .title = "Draw a road",
        .description = "A road through points on the ground, one step of the undo: rounded at them, laid on the ground with its waves "
                       "smoothed, the ground brought to it; a deck where it crosses a track on the level, a rounded junction where its "
                       "end or itself meets another road. An end at another road's end makes one road of the two. Settings left out: "
                       "the Fill window's. preview true: shown in the picture as being drawn, its last point under the cursor, and "
                       "left so till road_finish.",
        .input_schema = object_schema(with_settings({{"points", typed_schema("array", "Route places, each {tile_x, tile_z, x, z}: x metres east and z north of the tile's centre.")},
                                                     {"name", typed_schema("string", "The object's name.")},
                                                     {"preview", typed_schema("boolean", "Shown as being drawn.")}}),
                                      {"points"}),
        .changes = true,
        .call =
            [this, off, points_of, step](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                std::string why;
                const auto points = points_of(args, why);
                if (!why.empty()) return reply(mcp::text_result(why, true));
                const auto settings = road_settings_from(args, next);
                reply(step([&] {
                    if (bool_of(args.find("preview"), false)) {
                        if (!on_) return mcp::text_result("set_tool fill, fill_mode road first: the road is shown as being drawn", true);
                        if (points.size() < 2) return mcp::text_result("points: two at least", true);
                        const auto was = std::exchange(next, settings);
                        const bool begun = begin(points.front());
                        next = was;
                        if (!begun) return mcp::text_result("not begun", true);
                        for (std::size_t i = 1; i + 1 < points.size(); ++i) add_point(points[i]);
                        move_to(points.back());
                        lay_draft(true);
                        return mcp::text_result(json5::write(describe(draft_->key, false), {.strict = true}));
                    }
                    std::string error;
                    const auto key = draw(points, settings, string_of(args.find("name")), error);
                    return key ? mcp::text_result(json5::write(describe(*key, false), {.strict = true})) : mcp::text_result(error, true);
                }));
            },
    });

    endpoint.add_tool({
        .name = "road_finish",
        .title = "End the road being drawn",
        .description = "The road road_draw shows as a preview (or the person is drawing): kept as it is shown, or dropped.",
        .input_schema = object_schema({{"keep", typed_schema("boolean", "false: dropped, the ground as it was.")}}, {"keep"}),
        .changes = true,
        .call =
            [this, step](const json5::Value& args, const mcp::Reply& reply) {
                if (!drawing()) return reply(mcp::text_result("no road is being drawn", true));
                if (!bool_of(args.find("keep"), false)) {
                    drop();
                    return reply(mcp::text_result("dropped"));
                }
                const auto key = draft_->key;
                if (draft_->moving) add_point(glm::dvec3(*draft_->moving));
                reply(step([&] { return finish() ? mcp::text_result(json5::write(describe(key, false), {.strict = true})) : mcp::text_result("too short", true); }));
            },
    });

    endpoint.add_tool({
        .name = "road_set",
        .title = "Change a road",
        .description = "A road's settings or its points changed, one step of the undo: it is laid again, its ground with it. again: laid "
                       "anew on the ground as it is. crossings true: a level crossing's object put on each track crossed that has none "
                       "(the model chosen in the Track objects window, else the route's most used).",
        .input_schema = object_schema(with_settings({{"id", typed_schema("integer", "The road.")},
                                                     {"points", typed_schema("array", "All its points anew: {tile_x, tile_z, x, z, radius}; radius m of the bend there, 0 or none: as much as there is room for.")},
                                                     {"name", typed_schema("string", "Its name.")},
                                                     {"again", typed_schema("boolean", "Laid on the ground again.")},
                                                     {"crossings", typed_schema("boolean", "The level crossings' objects.")}}),
                                      {"id"}),
        .changes = true,
        .call =
            [this, off, points_of, step](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(number_of(args.find("id"), 0))};
                auto* object = world_->find(key);
                const auto* road = object ? object->get<TrackRoad>() : nullptr;
                if (!road) return reply(mcp::text_result("no such road", true));
                std::string why;
                const auto points = points_of(args, why);
                if (!why.empty()) return reply(mcp::text_result(why, true));
                reply(step([&]() -> mcp::ToolResult {
                    if (const auto name = string_of(args.find("name")); !name.empty() && name != object->name) world_->rename(key, name);
                    RoadFields now = road_settings_from(args, *road);
                    if (!points.empty()) {
                        const auto& origin = object->transform().position;
                        now.points.clear();
                        for (std::size_t i = 0; i < points.size(); ++i)
                            now.points.push_back({rounded(points[i] - origin, 0.01), (std::max)(0.0, number_of(args.find("points")->items[i].find("radius"), 0.0))});
                    }
                    if (!(now == *road))
                        if (const auto error = change(key, [&](RoadFields& fields) { fields = now; }, tr("Change a road")); !error.empty()) return mcp::text_result(error, true);
                    if (bool_of(args.find("again"), false))
                        if (const auto error = lay_again(key); !error.empty()) return mcp::text_result(error, true);
                    if (bool_of(args.find("crossings"), false))
                        if (const auto error = place_crossings(key); !error.empty()) return mcp::text_result(error, true);
                    return mcp::text_result(json5::write(describe(key, false), {.strict = true}));
                }));
            },
    });
}

} // namespace openrts::editor
