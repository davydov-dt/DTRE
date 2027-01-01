// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "fence_tools.hpp"

#include "fill_tools.hpp"
#include "fill_ui.hpp"
#include "material_library.hpp"
#include "road_tools.hpp"
#include "terrain_tools.hpp"
#include "track_object_common.hpp"

#include <openrts/scene/components.hpp>
#include <openrts/track/chainage.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace openrts::editor {

namespace json5 = core::json5;
using namespace objects_common;
using namespace fill_ui;
using track::FenceFields;
using track::FenceGate;
using track::FenceKind;
using track::FenceLine;
using track::FencePaint;
using track::FencePoint;
using track::TrackFence;
using ui::tr;
using ui::trf;

namespace {

constexpr ImU32 colour_fence = IM_COL32(150, 215, 255, 235);
constexpr ImU32 colour_hover = IM_COL32(255, 255, 255, 150);
constexpr ImU32 colour_edge = IM_COL32(8, 14, 22, 170);
constexpr ImU32 colour_landed = IM_COL32(140, 255, 150, 235);
constexpr float grab_pixels = 10.0f, drag_pixels = 4.0f;
constexpr double shortest = 1.0;        // m
constexpr double nearest_points = 0.3;  // m
constexpr double nearest_track = 2.0;   // m: no nearer the axis than this
constexpr double farthest_track = 40.0; // m from it, a fence along it
constexpr double farthest_drawn = 1500.0;
constexpr double level_let = 0.005;     // m a post may be off the ground

[[nodiscard]] glm::dvec2 plan_of(const glm::dvec3& p) noexcept { return {p.x, p.z}; }
[[nodiscard]] double rounded(const double v, const double to) { return std::round(v / to) * to; }
[[nodiscard]] glm::dvec3 rounded(const glm::dvec3& p, const double to) { return {rounded(p.x, to), rounded(p.y, to), rounded(p.z, to)}; }
[[nodiscard]] float apart(const ImVec2 a, const ImVec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }

template <typename T, std::size_t n>
using Words = std::array<std::pair<const char*, T>, n>;
constexpr Words<FenceKind, 5> kind_words{
    {{"concrete", FenceKind::concrete}, {"sheet", FenceKind::sheet}, {"mesh", FenceKind::mesh}, {"railing", FenceKind::railing}, {"wall", FenceKind::wall}}};
constexpr Words<FencePaint, 3> paint_words{{{"green", FencePaint::green}, {"brown", FencePaint::brown}, {"grey", FencePaint::grey}}};
template <typename T, std::size_t n>
[[nodiscard]] const char* word_of(const Words<T, n>& words, const T value) {
    for (const auto& [word, v] : words)
        if (v == value) return word;
    return words.front().first;
}
template <typename T, std::size_t n>
[[nodiscard]] T of_word(const Words<T, n>& words, const std::string& word, const T otherwise) {
    for (const auto& [w, v] : words)
        if (word == w) return v;
    return otherwise;
}

// Places of the route from an object's, and back.
[[nodiscard]] glm::dvec3 to_route(const scene::Object& object, const glm::dvec3& p) {
    const auto& t = object.transform();
    return t.position + glm::dquat(t.rotation) * (glm::dvec3(t.scale) * p);
}
[[nodiscard]] glm::dvec3 to_object(const scene::Object& object, const glm::dvec3& p) {
    const auto& t = object.transform();
    auto local = glm::inverse(glm::dquat(t.rotation)) * (p - t.position);
    for (int i = 0; i < 3; ++i) local[i] = std::abs(t.scale[i]) > 1e-9 ? local[i] / t.scale[i] : 0.0;
    return rounded(local, 0.01);
}

[[nodiscard]] double run_of(const std::vector<FencePoint>& points) {
    double length = 0.0;
    for (std::size_t i = 1; i < points.size(); ++i) length += glm::length(plan_of(points[i].place) - plan_of(points[i - 1].place));
    return length;
}

} // namespace

void set_fence_kind(FenceFields& fence, const FenceKind kind) {
    fence.kind = kind;
    fence.height = track::fence_height_of(kind);
    fence.step = track::fence_step_of(kind);
    fence.stepped = track::fence_stepped_of(kind);
}

FenceFields fence_settings(const FenceFields& fence) {
    FenceFields out = fence;
    out.points.clear();
    out.gates.clear();
    out.levels.clear();
    out.length = 0.0;
    return out;
}

json5::Value fence_settings_value(const FenceFields& f) {
    return mcp::object_value({{"kind", mcp::string_value(word_of(kind_words, f.kind))},
                              {"height", mcp::number_value(f.height)},
                              {"step", mcp::number_value(f.step)},
                              {"stepped", mcp::boolean_value(f.stepped)},
                              {"paint", mcp::string_value(word_of(paint_words, f.paint))},
                              {"material", mcp::string_value(f.material.path)},
                              {"material_size", mcp::number_value(f.material_size)}});
}

FenceFields fence_settings_from(const json5::Value& v, FenceFields base) {
    if (const auto kind = of_word(kind_words, string_of(v.find("kind")), base.kind); kind != base.kind) set_fence_kind(base, kind);
    base.height = std::clamp(number_of(v.find("height"), base.height), track::fence_height_least, track::fence_height_most);
    base.step = std::clamp(number_of(v.find("step"), base.step), track::fence_step_least, track::fence_step_most);
    base.stepped = bool_of(v.find("stepped"), base.stepped);
    base.paint = of_word(paint_words, string_of(v.find("paint")), base.paint);
    base.material.path = string_of(v.find("material"), base.material.path);
    base.material_size = std::clamp(number_of(v.find("material_size"), base.material_size), 0.1, 100.0);
    return base;
}

FenceTools::FenceTools(RoadTools& roads) : roads_(roads) { roads_.set_fences(this); }
FenceTools::~FenceTools() { roads_.set_fences(nullptr); }

// ---- What it works on -------------------------------------------------------

scene::Scene* FenceTools::track_scene() { return world_ && world_->active() ? world_->scene(SceneKey::track_scene()) : nullptr; }
void FenceTools::changed() { world_->changed(SceneKey::track_scene()); }

void FenceTools::update(const FillFrame& frame, const bool on) {
    frame_ = &frame;
    World* world = frame.world && frame.terrain ? frame.world : nullptr;
    const void* route = world && world->active() ? world->content() : nullptr;
    if (world != world_ || route != route_) {
        world_ = world;
        route_ = route;
        draft_.reset();
        held_.reset();
        shown_.clear();
        shown_seen_ = ~0ull;
        gate_next_ = false;
    }
    on_ = on;
    if (!world_ || !world_->active()) return;
    // The step ended by another (the project closed): nothing goes on.
    if (draft_ && !world_->stepping()) draft_.reset();
    if (!on && draft_ && draft_->what != Draft::What::set) (void)finish();
    if (!on) held_.reset(), gate_next_ = false;
}

const std::map<scene::ObjectId, FenceTools::Shown>& FenceTools::shown() {
    const auto revision = world_ && world_->active() ? world_->track_revision() : 0;
    if (revision == shown_seen_) return shown_;
    shown_seen_ = revision;
    std::map<scene::ObjectId, Shown> now;
    if (auto* s = track_scene()) {
        const track::PieceSource pieces = world_->track_pieces();
        for (const auto* object : s->ordered()) {
            const auto* fence = object->get<TrackFence>();
            if (!fence || object->parent()) continue;
            auto line = std::make_shared<const FenceLine>(*object, *s, pieces);
            now[object->id()] = {*fence, line->ok() ? std::move(line) : nullptr, fence->points.empty() && object->get<track::TrackAttachment>() != nullptr};
        }
    }
    shown_ = std::move(now);
    return shown_;
}

std::optional<ObjectKey> FenceTools::chosen() {
    if (!world_ || !world_->active()) return std::nullopt;
    const auto& choice = world_->choice();
    for (auto it = choice.rbegin(); it != choice.rend(); ++it)
        if (it->scene.track)
            if (const auto* object = world_->find(*it); object && track::is_fence_object(*object)) return *it;
    return std::nullopt;
}

std::optional<ObjectKey> FenceTools::fence_at(const glm::dvec2& place, const double reach) {
    std::optional<ObjectKey> best;
    double nearest = reach;
    for (const auto& [id, one] : shown())
        if (one.line)
            if (const auto near = one.line->nearest(place); near.distance < nearest) nearest = near.distance, best = ObjectKey{SceneKey::track_scene(), id};
    return best;
}

// ---- Standing on the ground ------------------------------------------------------

std::optional<double> FenceTools::under(const double x, const double z) {
    const auto ground = frame_ && frame_->terrain ? frame_->terrain->tiles().height({x, z}) : std::nullopt;
    const auto surface = roads_.surface_at(x, z);
    if (!surface) return ground;
    return ground ? (std::max)(*surface, *ground) : *surface;
}

void FenceTools::stand(scene::Object& object) {
    auto* fence = object.get<TrackFence>();
    if (!fence) return;
    const FenceLine line(object, *track_scene(), world_->track_pieces());
    const double base = object.transform().position.y;
    std::vector<double> levels(line.level_count());
    for (std::size_t i = 0; i < levels.size(); ++i) {
        const auto place = line.at(line.level_at(i));
        const auto y = under(place.plan.x, place.plan.y);
        levels[i] = y ? rounded(*y - base, 0.001) : i > 0 ? levels[i - 1] : 0.0;
    }
    if (levels.size() == fence->levels.size()
        && std::equal(levels.begin(), levels.end(), fence->levels.begin(), [](const double a, const double b) { return std::abs(a - b) <= level_let; }))
        return;
    fence->levels = std::move(levels);
}

void FenceTools::follow() {
    auto* s = track_scene();
    if (!s || !frame_ || !frame_->terrain) return;
    std::vector<scene::Object*> all;
    for (auto* object : s->ordered())
        if (track::is_fence_object(*object) && !object->parent()) all.push_back(object);
    bool any = false;
    for (auto* object : all) {
        auto& fence = *object->get<TrackFence>();
        const auto was = fence.levels;
        stand(*object);
        if (fence.levels == was) continue;
        // (Touched as it was before.)
        auto now = std::exchange(fence.levels, was);
        world_->touch({SceneKey::track_scene(), object->id()});
        fence.levels = std::move(now);
        any = true;
    }
    if (any) changed();
}

// ---- A fence under way -------------------------------------------------------------

std::string FenceTools::new_name() {
    std::set<std::string> names;
    for (const auto* object : track_scene()->ordered())
        if (track::is_fence_object(*object)) names.insert(object->name);
    for (std::size_t n = names.size() + 1;; ++n)
        if (auto name = trf("Fence %zu", n); !names.contains(name)) return name;
}

// On another fence's end or point, near enough in the picture.
glm::dvec3 FenceTools::land(const glm::dvec3& place, const scene::ObjectId but, const bool magnet, bool* landed) {
    if (landed) *landed = false;
    if (!magnet) return place;
    double nearest = (std::max)(0.3, metres_per_pixel_ * 14.0);
    auto out = place;
    const auto look = [&](const glm::dvec2& p) {
        const double away = glm::length(p - plan_of(place));
        if (away >= nearest) return;
        nearest = away;
        out = {p.x, place.y, p.y};
        if (landed) *landed = true;
    };
    for (const auto& [id, one] : shown()) {
        if (id == but || !one.line) continue;
        look(one.line->at(0.0).plan);
        for (const double c : one.line->corners()) look(one.line->at(c).plan);
        look(one.line->at(one.line->length()).plan);
    }
    return out;
}

bool FenceTools::begin(const glm::dvec3& place, const bool magnet) {
    auto* s = track_scene();
    if (!s || draft_ || world_->stepping()) return false;
    result_.clear();
    std::optional<track::TrackPlaceFound> found;
    if (beside_track) {
        found = track::nearest_track_place(roads_.tracks(), place, farthest_track);
        if (!found) {
            result_ = tr("No track near: a fence along it begins within 40 m.");
            return false;
        }
    }
    const auto key = world_->make_object(SceneKey::track_scene(), new_name());
    auto* object = key ? world_->find(*key) : nullptr;
    if (!object) return false;
    auto& fence = object->add<TrackFence>() = fence_settings(next);
    draft_ = Draft{.key = *key, .made = true, .along = beside_track, .step = tr("Build a fence")};
    if (found) {
        auto& attachment = object->add<track::TrackAttachment>();
        attachment.track = reflect::ObjectRef{found->track};
        attachment.path = found->path;
        attachment.distance = rounded(found->distance, 0.1);
        const double aside = glm::dot(plan_of(place) - plan_of(found->pose.position), track::right(found->pose.heading));
        attachment.side = aside < 0.0 ? track::TrackSide::left : track::TrackSide::right;
        attachment.sideways = (std::max)(rounded(std::abs(aside), 0.1), nearest_track);
        draft_->way = TrackWay(*s, world_->track_pieces(), track::spot_of(attachment), false, true);
    } else {
        const auto at = land(place, key->id, magnet);
        object->transform().position = {std::round(at.x), rounded(at.y, 0.1), std::round(at.z)};
        draft_->points = {{to_object(*object, at)}};
        fence.points = draft_->points;
    }
    world_->hold_step([this] { (void)finish(); });
    put_draft();
    return true;
}

void FenceTools::move_to(const glm::dvec3& place, const bool magnet) {
    if (!draft_ || draft_->what == Draft::What::set) return;
    if (draft_->what == Draft::What::gate) {
        const auto it = shown().find(draft_->key.id);
        if (it == shown_.end() || !it->second.line || draft_->point >= it->second.fields.gates.size()) return;
        const double half = it->second.fields.gates[draft_->point].width * 0.5, length = it->second.line->length();
        const double at = rounded(std::clamp(it->second.line->nearest(plan_of(place)).along, (std::min)(half, length * 0.5), (std::max)(length - half, length * 0.5)), magnet ? 0.1 : 0.01);
        auto& gate = world_->find(draft_->key)->get<TrackFence>()->gates[draft_->point];
        if (gate.at == at) return;
        gate.at = at;
        changed();
        return;
    }
    if (draft_->along) {
        double along = draft_->way.nearest(plan_of(place)).along;
        if (magnet) along = std::round(along);
        if (!draft_->way.back) along = (std::max)(along, shortest);
        if (along == draft_->reached) return;
        draft_->reached = along;
    } else {
        const auto at = land(place, draft_->key.id, magnet);
        if (draft_->moving && glm::length(*draft_->moving - at) < 0.02) return;
        draft_->moving = at;
    }
    put_draft();
}

void FenceTools::add_point(const glm::dvec3& place, const bool magnet) {
    if (!drawing() || draft_->along) return;
    move_to(place, magnet);
    const auto* object = world_->find(draft_->key);
    if (!object || !draft_->moving) return;
    const auto at = to_object(*object, *draft_->moving);
    if (glm::length(plan_of(at) - plan_of(draft_->points.back().place)) <= nearest_points) return;
    draft_->points.push_back({at});
    put_draft();
}

void FenceTools::put_draft() {
    auto* object = world_->find(draft_->key);
    auto* fence = object ? object->get<TrackFence>() : nullptr;
    if (!fence) return;
    if (!draft_->along) {
        fence->points = draft_->points;
        if (draft_->moving) {
            const auto at = to_object(*object, *draft_->moving);
            if (draft_->what == Draft::What::point) fence->points[draft_->point].place = at;
            else if (glm::length(plan_of(at) - plan_of(draft_->points.back().place)) > nearest_points) fence->points.push_back({at});
        }
    } else if (auto* attachment = object->get<track::TrackAttachment>()) {
        const auto& way = draft_->way;
        const track::PieceSource pieces = world_->track_pieces();
        const double length = std::abs(draft_->reached);
        const auto side_of = [&](const bool reversed) {
            // On the same side of the track, whichever way it runs along it.
            if (reversed != attachment->reversed) attachment->side = attachment->side == track::TrackSide::right ? track::TrackSide::left : track::TrackSide::right;
            attachment->reversed = reversed;
        };
        if (draft_->what == Draft::What::first) {
            const auto at = track::walk_track(*track_scene(), pieces, way.spot, way.reversed, length);
            attachment->track = reflect::ObjectRef{at.spot.track};
            attachment->path = at.spot.path;
            attachment->distance = at.spot.distance;
            // (Another path may run the other way: the fence itself does not turn.)
            attachment->reversed = !at.reversed;
            fence->length = at.walked;
        } else {
            side_of(way.reversed != (draft_->reached < 0.0));
            fence->length = length;
        }
        (void)track::follow_track(*object, pieces);
    }
    stand(*object);
    changed();
}

bool FenceTools::finish() {
    if (!draft_ || !world_) return false;
    const auto draft = std::move(*draft_);
    draft_.reset();
    auto* object = world_->find(draft.key);
    auto* fence = object ? object->get<TrackFence>() : nullptr;
    if (fence && draft.what == Draft::What::draw && !draft.along) fence->points = draft.points;
    if (!fence || (draft.along ? fence->length : run_of(fence->points)) < shortest) {
        world_->cancel();
        if (draft.made) result_ = tr("Too short for a fence.");
        return false;
    }
    stand(*object);
    changed();
    world_->commit(draft.step);
    if (draft.made && world_->find(draft.key)) world_->choose(std::span(&draft.key, 1));
    result_.clear();
    return true;
}

void FenceTools::drop() {
    if (!draft_) return;
    draft_.reset();
    world_->cancel();
}

bool FenceTools::hold(const ObjectKey& key, const Draft::What what, const std::string& step) {
    auto* object = world_ && world_->active() && key.scene.track ? world_->find(key) : nullptr;
    const auto* fence = object ? object->get<TrackFence>() : nullptr;
    if (!fence || draft_ || world_->stepping()) return false;
    if (const auto why = world_->why_fixed(key); !why.empty()) {
        result_ = why;
        return false;
    }
    world_->touch(key);
    draft_ = Draft{.key = key, .what = what, .along = fence->points.empty(), .points = fence->points, .step = step};
    world_->hold_step([this] { (void)finish(); });
    return true;
}

bool FenceTools::grab_point(const ObjectKey& key, const std::size_t point) {
    const auto* object = world_ && world_->active() ? world_->find(key) : nullptr;
    const auto* fence = object ? object->get<TrackFence>() : nullptr;
    if (!fence || point >= fence->points.size() || !hold(key, Draft::What::point, tr("Move a fence's point"))) return false;
    draft_->point = point;
    return true;
}

std::optional<std::size_t> FenceTools::insert_point(const ObjectKey& key, const glm::dvec3& place) {
    const auto it = shown().find(key.id);
    if (it == shown_.end() || !it->second.line || it->second.along) return std::nullopt;
    const auto near = it->second.line->nearest(plan_of(place));
    const auto corners = it->second.line->corners();
    const auto at = it->second.line->point(near.along);
    if (!hold(key, Draft::What::point, tr("Add a fence's point"))) return std::nullopt;
    const auto before = static_cast<std::size_t>(std::count_if(corners.begin(), corners.end(), [&](const double c) { return c <= near.along; })) + 1;
    draft_->points.insert(draft_->points.begin() + static_cast<std::ptrdiff_t>((std::min)(before, draft_->points.size())), FencePoint{to_object(*world_->find(key), at)});
    draft_->point = (std::min)(before, draft_->points.size() - 1);
    put_draft();
    return draft_->point;
}

std::string FenceTools::remove_point(const ObjectKey& key, const std::size_t point) {
    return change(
        key,
        [&](FenceFields& f) {
            if (point < f.points.size()) f.points.erase(f.points.begin() + static_cast<std::ptrdiff_t>(point));
        },
        tr("Remove a fence's point"));
}

bool FenceTools::grab_end(const ObjectKey& key, const bool last) {
    const auto* object = world_ && world_->active() ? world_->find(key) : nullptr;
    const auto* attachment = object ? object->get<track::TrackAttachment>() : nullptr;
    const auto* fence = object ? object->get<TrackFence>() : nullptr;
    if (!attachment || !fence || !fence->points.empty() || !track_scene()->find(attachment->track.id)) return false;
    if (!hold(key, last ? Draft::What::last : Draft::What::first, tr("Move a fence's end"))) return false;
    const track::PieceSource pieces = world_->track_pieces();
    if (last) {
        draft_->way = TrackWay(*track_scene(), pieces, track::spot_of(*attachment), attachment->reversed, false);
        draft_->reached = fence->length;
        return true;
    }
    const auto end = track::walk_track(*track_scene(), pieces, track::spot_of(*attachment), attachment->reversed, fence->length);
    draft_->way = TrackWay(*track_scene(), pieces, end.spot, !end.reversed, false);
    draft_->reached = end.walked;
    return true;
}

bool FenceTools::grab_gate(const ObjectKey& key, const std::size_t gate) {
    const auto* object = world_ && world_->active() ? world_->find(key) : nullptr;
    const auto* fence = object ? object->get<TrackFence>() : nullptr;
    if (!fence || gate >= fence->gates.size() || !hold(key, Draft::What::gate, tr("Move a gate"))) return false;
    draft_->point = gate;
    return true;
}

// ---- The work ---------------------------------------------------------------------

std::optional<ObjectKey> FenceTools::draw(const std::span<const glm::dvec3> points, const FenceFields& settings, std::string& error) {
    if (!track_scene()) error = tr("The live world is off: open the project whose built route the game shows.");
    else if (world_->stepping()) error = tr("a gesture is under way in the editor: try again");
    else if (points.size() < 2) error = tr("A fence needs two points.");
    else {
        const auto was = std::exchange(next, settings);
        const bool beside = std::exchange(beside_track, false);
        std::optional<ObjectKey> key;
        if (begin(points.front(), false)) {
            key = draft_->key;
            for (std::size_t i = 1; i < points.size(); ++i) add_point(points[i], false);
            world_->find(*key)->get<TrackFence>()->gates = settings.gates;
            if (!finish()) key.reset();
        }
        next = was;
        beside_track = beside;
        if (!key) error = tr("Too short for a fence.");
        return key;
    }
    return std::nullopt;
}

std::optional<ObjectKey> FenceTools::draw_along(const glm::dvec3& from, const glm::dvec3& to, const FenceFields& settings, std::string& error) {
    if (!track_scene()) error = tr("The live world is off: open the project whose built route the game shows.");
    else if (world_->stepping()) error = tr("a gesture is under way in the editor: try again");
    else {
        const auto was = std::exchange(next, settings);
        const bool beside = std::exchange(beside_track, true);
        std::optional<ObjectKey> key;
        if (begin(from)) {
            key = draft_->key;
            move_to(to, false);
            world_->find(*key)->get<TrackFence>()->gates = settings.gates;
            if (!finish()) key.reset();
        }
        next = was;
        beside_track = beside;
        if (!key) error = result_.empty() ? std::string(tr("Too short for a fence.")) : result_;
        return key;
    }
    return std::nullopt;
}

std::string FenceTools::change(const ObjectKey& key, const std::function<void(FenceFields&)>& change, const std::string& step) {
    auto* object = world_ && world_->active() && key.scene.track ? world_->find(key) : nullptr;
    auto* fence = object ? object->get<TrackFence>() : nullptr;
    if (!fence) return tr("Not a fence.");
    if (world_->stepping()) return tr("a gesture is under way in the editor: try again");
    if (const auto why = world_->why_fixed(key); !why.empty()) return why;
    world_->touch(key);
    FenceFields fields = *fence;
    const bool by_points = !fields.points.empty();
    change(fields);
    if (by_points && run_of(fields.points) < shortest) {
        world_->cancel();
        return tr("A fence needs two points.");
    }
    *fence = fields;
    stand(*object);
    changed();
    world_->commit(step);
    return {};
}

std::optional<std::size_t> FenceTools::add_gate(const ObjectKey& key, const glm::dvec3& place, const double width) {
    const auto it = shown().find(key.id);
    if (it == shown_.end() || !it->second.line) return std::nullopt;
    const double at = rounded(it->second.line->nearest(plan_of(place)).along, 0.1);
    const auto number = it->second.fields.gates.size();
    result_ = change(key, [&](FenceFields& f) { f.gates.push_back({at, std::clamp(width, track::fence_gate_least, track::fence_gate_most)}); }, tr("Add a gate"));
    if (!result_.empty()) return std::nullopt;
    return number;
}

std::string FenceTools::remove_gate(const ObjectKey& key, const std::size_t gate) {
    return change(
        key,
        [&](FenceFields& f) {
            if (gate < f.gates.size()) f.gates.erase(f.gates.begin() + static_cast<std::ptrdiff_t>(gate));
        },
        tr("Remove a gate"));
}

// ---- The picture ------------------------------------------------------------------

std::optional<ImVec2> FenceTools::on_screen(const glm::dvec3& route, const ImVec2 pos, const ImVec2 size) const {
    const auto& camera = frame_->frame->edit_camera;
    const glm::vec3 p(route - route_metres(camera.origin));
    const glm::mat4 projection = glm::perspective(camera.fov, camera.aspect, 0.05f, 10000.0f);
    const glm::vec4 clip = projection * camera.view * glm::vec4(p, 1.0f);
    if (clip.w <= 0.05f) return std::nullopt;
    const float x = clip.x / clip.w, y = clip.y / clip.w;
    if (std::abs(x) > 6.0f || std::abs(y) > 6.0f) return std::nullopt;
    return ImVec2{pos.x + (x + 1.0f) * 0.5f * size.x, pos.y + (1.0f - y) * 0.5f * size.y};
}

// Along its foot and along its top.
void FenceTools::draw_line(ImDrawList* list, const Shown& fence, const ImU32 colour, const float width, const ImVec2 pos, const ImVec2 size) const {
    if (!fence.line) return;
    const auto& camera = frame_->frame->edit_camera;
    const auto eye = route_metres(camera.origin) + glm::dvec3(camera.eye);
    const auto spans = track::fence_spans(fence.fields, *fence.line);
    for (const double over : {0.05, fence.fields.height}) {
        for (const auto& span : spans) {
            if (span.gate) continue;
            const auto a = fence.line->point(span.from), b = fence.line->point(span.to);
            if (glm::length(a - eye) > farthest_drawn) continue;
            const auto p = on_screen(a + glm::dvec3{0.0, over, 0.0}, pos, size), q = on_screen(b + glm::dvec3{0.0, over, 0.0}, pos, size);
            if (p && q) list->AddLine(*p, *q, colour, over > 1.0 ? width * 0.6f : width);
        }
    }
}

void FenceTools::draw_chosen(const ImVec2 pos, const ImVec2 size) {
    if (!frame_ || !track_scene()) return;
    const auto held = on_ ? chosen() : std::nullopt;
    for (const auto& key : world_->choice()) {
        if (!key.scene.track || (held && *held == key)) continue;
        if (const auto it = shown().find(key.id); it != shown_.end()) draw_line(ImGui::GetWindowDrawList(), it->second, colour_fence, 2.0f, pos, size);
    }
}

void FenceTools::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered, const std::optional<glm::dvec3>& cursor) {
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
    const auto handle = [&](const ImVec2 at, const bool lit, const bool square = false) {
        const float r = lit ? dot * 1.35f : dot;
        const ImU32 fill = lit ? colour_new : IM_COL32(255, 255, 255, 255);
        if (square) {
            list->AddRectFilled({at.x - r - 1.5f, at.y - r - 1.5f}, {at.x + r + 1.5f, at.y + r + 1.5f}, colour_edge);
            list->AddRectFilled({at.x - r, at.y - r}, {at.x + r, at.y + r}, fill);
            list->AddRect({at.x - r, at.y - r}, {at.x + r, at.y + r}, colour_fence, 0.0f, 0, 2.0f);
            return;
        }
        list->AddCircleFilled(at, r + 1.5f, colour_edge);
        list->AddCircleFilled(at, r, fill);
        list->AddCircle(at, r, colour_fence, 0, 2.0f);
    };
    const auto words = [&](const Shown& one) {
        auto text = trf("Length: %.0f m", one.line->length());
        if (one.along)
            if (const auto* object = world_->find(draft_ ? draft_->key : ObjectKey{}); object)
                if (const auto* a = object->get<track::TrackAttachment>()) text += "\n" + trf("From the track's axis: %.1f m", a->sideways);
        return text;
    };
    // Its handles: the points (along the track its ends), then the gates.
    struct Handle {
        Grip grip = Grip::none;
        std::size_t number = 0;
        ImVec2 at{};
    };
    const auto handles = [&](const Shown& one) {
        std::vector<Handle> out;
        const auto put = [&](const Grip grip, const std::size_t number, const double along) {
            if (const auto p = on_screen(one.line->point(along) + glm::dvec3{0.0, 0.05, 0.0}, pos, size)) out.push_back({grip, number, *p});
        };
        for (std::size_t i = 0; i < one.fields.gates.size(); ++i) put(Grip::gate, i, one.fields.gates[i].at);
        if (one.along) {
            put(Grip::first, 0, 0.0);
            put(Grip::last, 0, one.line->length());
            return out;
        }
        const auto& corners = one.line->corners();
        for (std::size_t i = 0; i < corners.size() + 2; ++i) put(Grip::point, i, i == 0 ? 0.0 : i <= corners.size() ? corners[i - 1] : one.line->length());
        return out;
    };

    // Something under way.
    if (draft_) {
        has_mouse_ = hovered;
        const bool draw = draft_->what == Draft::What::draw, set = draft_->what == Draft::What::set;
        if (cursor && !set) move_to(*cursor, magnet);
        const auto it = shown().find(draft_->key.id);
        if (it != shown_.end() && it->second.line) {
            const auto& one = it->second;
            draw_line(list, one, colour_fence, 2.0f, pos, size);
            for (const auto& h : handles(one))
                handle(h.at, (draft_->what == Draft::What::point && h.grip == Grip::point && h.number == draft_->point) || (draft_->what == Draft::What::gate && h.grip == Grip::gate && h.number == draft_->point)
                                 || (draft_->what == Draft::What::first && h.grip == Grip::first) || (draft_->what == Draft::What::last && h.grip == Grip::last),
                       h.grip == Grip::gate);
            if (!set && cursor) label_at(list, io.MousePos, words(one));
        } else if (draw && !draft_->points.empty()) {
            if (const auto* object = world_->find(draft_->key))
                if (const auto p = on_screen(to_route(*object, draft_->points.front().place), pos, size)) handle(*p, true);
        }
        if (draw && !draft_->along && cursor) {
            bool landed = false;
            const auto at = land(*cursor, draft_->key.id, magnet, &landed);
            if (const auto p = on_screen(at, pos, size); p && landed) list->AddCircle(*p, dot * 2.4f, colour_landed, 0, 3.0f);
        }
        line_ = !draw            ? tr("Let go to keep it there; Esc puts it back.")
                : draft_->along ? tr("A click ends the fence; Esc drops it.")
                                : tr("Click adds a point; Enter or a double click ends; Backspace takes one back.");
        list->PopClipRect();
        if (set) return;
        if (!draw) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) (void)finish();
            return;
        }
        if (!hovered || io.KeyAlt || !cursor) return;
        if (draft_->along) {
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && std::abs(draft_->reached) >= shortest) (void)finish();
        } else if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) (void)finish();
        else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) add_point(*cursor, magnet);
        return;
    }

    // The chosen fence's handles; what the mouse is over.
    const auto active = chosen();
    const auto& all = shown();
    std::optional<Handle> over;
    const auto mine = active ? all.find(active->id) : all.end();
    if (mine != all.end() && mine->second.line) {
        draw_line(list, mine->second, colour_fence, 2.5f, pos, size);
        const auto places = handles(mine->second);
        float nearest = grab_pixels + dot;
        for (const auto& h : places)
            if (hovered && !gate_next_ && apart(h.at, io.MousePos) < nearest) nearest = apart(h.at, io.MousePos), over = h;
        for (const auto& h : places) handle(h.at, over && over->grip == h.grip && over->number == h.number, h.grip == Grip::gate);
    }
    std::optional<ObjectKey> under_mouse;
    if (cursor && hovered && !over) under_mouse = fence_at(plan_of(*cursor), (std::max)(0.4, metres_per_pixel_ * 8.0));
    const bool own = active && under_mouse && *under_mouse == *active;
    if (under_mouse && !own && !gate_next_)
        if (const auto it = all.find(under_mouse->id); it != all.end()) draw_line(list, it->second, colour_hover, 2.0f, pos, size);
    std::optional<double> gate_at;
    if ((own || gate_next_) && cursor && hovered && !over && mine != all.end() && mine->second.line) {
        const double along = mine->second.line->nearest(plan_of(*cursor)).along;
        if (const auto p = on_screen(mine->second.line->point(along), pos, size)) list->AddCircle(*p, dot, IM_COL32(255, 255, 255, 220), 0, 2.0f);
        if (gate_next_) gate_at = along;
    }
    // Along the track: where one would begin.
    std::optional<track::TrackPlaceFound> found;
    if (beside_track && cursor && hovered && !over && !under_mouse && !gate_next_) {
        found = track::nearest_track_place(roads_.tracks(), *cursor, farthest_track);
        if (found) {
            const auto a = on_screen(found->pose.position, pos, size), b = on_screen(*cursor, pos, size);
            if (a && b) list->AddLine(*a, *b, colour_fence, 1.5f);
            if (b) handle(*b, false);
            label_at(list, io.MousePos, trf("From the track's axis: %.1f m", (std::max)(found->aside, nearest_track)));
        }
    }
    list->PopClipRect();

    if (gate_next_) line_ = tr("Click the fence where the gate is to be.");
    else if (over && over->grip == Grip::gate) line_ = tr("Drag the gate along the fence; Backspace takes it away.");
    else if (over && over->grip == Grip::point) line_ = tr("Drag the point; Backspace takes it away.");
    else if (over) line_ = tr("Drag the fence's end along the track.");
    else if (own && !mine->second.along) line_ = tr("Drag to bend it here.");
    else if (under_mouse && !own) line_ = tr("Click chooses this fence.");
    else if (own) line_.clear();
    else if (!result_.empty()) line_ = result_;
    else line_ = beside_track ? tr("Click where the fence begins, as far from the track as it is to stand.") : tr("Click where the fence begins.");

    if (held_) {
        has_mouse_ = true;
        const auto held = *held_;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || !active) {
            held_.reset();
            return;
        }
        if (apart(io.MousePos, held.from) < drag_pixels) return;
        held_.reset();
        switch (held.grip) {
        case Grip::point: (void)grab_point(*active, held.number); break;
        case Grip::gate: (void)grab_gate(*active, held.number); break;
        case Grip::first:
        case Grip::last: (void)grab_end(*active, held.grip == Grip::last); break;
        case Grip::none: (void)insert_point(*active, held.place); break;
        }
        return;
    }
    if (!hovered || io.KeyAlt || !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return;
    has_mouse_ = true;
    if (gate_next_) {
        if (gate_at && active) (void)add_gate(*active, *cursor);
        gate_next_ = false;
    } else if (over) held_ = Held{over->grip, over->number, {}, io.MousePos};
    else if (own && cursor) held_ = Held{Grip::none, 0, *cursor, io.MousePos};
    else if (under_mouse) world_->choose(std::span(&*under_mouse, 1));
    else if (cursor) (void)begin(*cursor, magnet);
}

bool FenceTools::take_material(const ImVec2 pos, const ImVec2 size, const std::optional<glm::dvec3>& cursor) {
    if (!world_ || !world_->active() || !cursor || world_->stepping() || size.x < 1.0f) return false;
    const auto* dragged = ImGui::GetDragDropPayload();
    if (!dragged || !dragged->IsDataType(material_payload)) return false;
    const auto at = fence_at(plan_of(*cursor), (std::max)(0.4, metres_per_pixel_ * 8.0));
    if (!at) return false;
    bool taken = false;
    if (ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload(material_payload, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
            taken = true;
            auto* list = ImGui::GetWindowDrawList();
            list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
            if (const auto it = shown().find(at->id); it != shown_.end()) draw_line(list, it->second, colour_new, 3.0f, pos, size);
            list->PopClipRect();
            if (payload->IsDelivery()) {
                const std::string source(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
                result_ = change(*at, [&](FenceFields& f) { f.material.path = source; }, tr("A fence's material"));
                world_->choose(std::span(&*at, 1));
            }
        }
        ImGui::EndDragDropTarget();
    }
    return taken;
}

void FenceTools::shortcuts() {
    if (!world_ || !world_->active()) return;
    if (drawing()) {
        if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) (void)finish();
        else if (ImGui::IsKeyPressed(ImGuiKey_Backspace, false) || ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) {
            if (!draft_->along && draft_->points.size() > 1) {
                draft_->points.pop_back();
                put_draft();
            } else {
                drop();
            }
        }
        return;
    }
    if (draft_ || !ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) return;
    // The gate or the point under the mouse.
    const auto active = chosen();
    const auto view = ui::game_view();
    if (!active || view.size.x <= 0.0f) return;
    const auto it = shown().find(active->id);
    if (it == shown_.end() || !it->second.line) return;
    const auto& one = it->second;
    const auto mouse = ImGui::GetIO().MousePos;
    float nearest = grab_pixels * 2.0f;
    std::optional<std::pair<bool, std::size_t>> over; // (a gate, its number)
    const auto look = [&](const bool gate, const std::size_t number, const double along) {
        if (const auto p = on_screen(one.line->point(along), view.pos, view.size); p && apart(*p, mouse) < nearest) nearest = apart(*p, mouse), over = std::pair{gate, number};
    };
    for (std::size_t i = 0; i < one.fields.gates.size(); ++i) look(true, i, one.fields.gates[i].at);
    if (!one.along) {
        const auto& corners = one.line->corners();
        for (std::size_t i = 0; i < corners.size() + 2; ++i) look(false, i, i == 0 ? 0.0 : i <= corners.size() ? corners[i - 1] : one.line->length());
    }
    if (over) result_ = over->first ? remove_gate(*active, over->second) : remove_point(*active, over->second);
}

bool FenceTools::escape() {
    if (held_) {
        held_.reset();
        return true;
    }
    if (gate_next_) {
        gate_next_ = false;
        return true;
    }
    if (!draft_) return false;
    drop();
    result_ = tr("Not kept (Esc).");
    return true;
}

// ---- The window ------------------------------------------------------------------

bool FenceTools::settings_ui(FenceFields& s) {
    bool changed = false;
    const char* kinds[] = {tr("Concrete panels"), tr("Sheets"), tr("Wire mesh"), tr("Railing##fence"), tr("Wall##fence")};
    int kind = static_cast<int>(s.kind);
    if (choice_buttons(kinds, 5, kind)) {
        set_fence_kind(s, static_cast<FenceKind>(kind));
        changed = true;
    }
    changed |= float_row(tr("Height"), "##fence_height", s.height, 0.5f, 4.0f, tr("%.1f m"));
    if (s.kind != FenceKind::wall) changed |= float_row(tr("Between posts"), "##fence_step", s.step, static_cast<float>(track::fence_step_least), static_cast<float>(track::fence_step_most), tr("%.1f m"));
    const char* slopes[] = {tr("In steps"), tr("Along the slope")};
    int slope = s.stepped ? 0 : 1;
    ui::wrapped_text(tr("On a slope"));
    if (choice_buttons(slopes, 2, slope)) {
        s.stepped = slope == 0;
        changed = true;
    }
    ImGui::Spacing();
    ImGui::SetNextItemOpen(more, ImGuiCond_Once);
    more = ImGui::CollapsingHeader(tr("More##fence"));
    if (!more) return changed;
    if (s.kind == FenceKind::sheet) {
        const char* paints[] = {tr("Green"), tr("Brown"), tr("Grey")};
        int paint = static_cast<int>(s.paint);
        ui::wrapped_text(tr("Colour"));
        if (choice_buttons(paints, 3, paint)) {
            s.paint = static_cast<FencePaint>(paint);
            changed = true;
        }
    }
    if (s.kind == FenceKind::railing) return changed;
    const std::string material = s.material.path.empty() ? std::string(tr("Its own material: drag one here")) : file_name(s.material.path);
    if (ImGui::BeginChild("##fence_material", {0.0f, ImGui::GetFrameHeight() * 1.6f}, ImGuiChildFlags_Borders)) ui::wrapped_text(material.c_str());
    ImGui::EndChild();
    if (ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload(material_payload)) {
            s.material.path.assign(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
            changed = true;
        }
        ImGui::EndDragDropTarget();
    }
    if (!s.material.path.empty()) {
        if (ImGui::Button(tr("Remove##fence_material"))) {
            s.material.path.clear();
            changed = true;
        }
        changed |= float_row(tr("Its picture covers"), "##fence_material_size", s.material_size, 0.5f, 20.0f, tr("%.1f m"), true);
    }
    return changed;
}

// The chosen fence's gates.
bool FenceTools::gates_ui(FenceFields& s, const double length) {
    bool changed = false;
    std::optional<std::size_t> remove;
    for (std::size_t i = 0; i < s.gates.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ui::wrapped_text(trf("Gate at %.0f m", s.gates[i].at).c_str());
        changed |= float_row(tr("Its width"), "##gate_width", s.gates[i].width, 1.0f, static_cast<float>((std::min)(12.0, length)), tr("%.1f m"));
        if (ImGui::Button(tr("Remove##gate"))) remove = i;
        ImGui::PopID();
    }
    if (remove) {
        s.gates.erase(s.gates.begin() + static_cast<std::ptrdiff_t>(*remove));
        changed = true;
    }
    return changed;
}

void FenceTools::draw_ui() {
    if (!track_scene()) {
        ui::wrapped_hint(tr("The route has no track scene."));
        return;
    }
    const auto key = draft_ ? std::optional(draft_->key) : chosen();
    auto* object = key ? world_->find(*key) : nullptr;
    auto* fence = object ? object->get<TrackFence>() : nullptr;
    if (fence) ui::wrapped_text(object->name.c_str());
    else ui::wrapped_hint(tr("The next fence:"));
    FenceFields settings = fence ? static_cast<FenceFields>(*fence) : next;
    bool changed = settings_ui(settings);
    if (changed) next = fence_settings(settings);
    const auto it = fence ? shown().find(key->id) : shown_.end();
    const double length = it != shown_.end() && it->second.line ? it->second.line->length() : 0.0;
    if (fence && !drawing()) {
        if (!settings.gates.empty()) ImGui::Separator();
        changed |= gates_ui(settings, length);
    }
    if (changed && fence) {
        if (!draft_) (void)hold(*key, Draft::What::set, tr("Change a fence"));
        if (draft_ && draft_->key == *key) {
            *fence = settings;
            this->changed();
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
        if (length > 0.0) ui::wrapped_text(trf("Length: %.0f m", length).c_str());
        if (ImGui::Button(tr("Done (Enter)##fence"))) (void)finish();
        const char* back = tr("Drop (Esc)##fence");
        ui::same_line_for(back);
        if (ImGui::Button(back)) drop();
        return;
    }
    if (fence && key) {
        if (length > 0.0) ui::wrapped_text(trf("Length: %.0f m", length).c_str());
        else ui::wrapped_text(tr("It is on no track."));
        if (ui::look::button(ui::look::Icon::none, tr("Add a gate"), {.selected = gate_next_})) gate_next_ = !gate_next_;
        if (it != shown_.end() && it->second.along)
            if (auto* a = object->get<track::TrackAttachment>()) {
                double from = a->sideways;
                if (float_row(tr("From the track's axis"), "##fence_sideways", from, static_cast<float>(nearest_track), static_cast<float>(farthest_track), tr("%.1f m"))) {
                    if (!draft_) (void)hold(*key, Draft::What::set, tr("Change a fence"));
                    if (draft_ && draft_->key == *key) {
                        a->sideways = rounded(from, 0.1);
                        (void)track::follow_track(*object, world_->track_pieces());
                        stand(*object);
                        this->changed();
                    }
                }
            }
    } else {
        const char* ways[] = {tr("By points"), tr("Along the track")};
        int way = beside_track ? 1 : 0;
        if (choice_buttons(ways, 2, way)) beside_track = way == 1;
        ui::wrapped_hint(beside_track ? tr("Click beside the track, then where it ends.") : tr("Click the fence's points on the ground."));
    }
    if (!result_.empty()) ui::wrapped_text(result_.c_str());
}

json5::Value FenceTools::settings_json() const {
    auto value = fence_settings_value(next);
    mcp::set_member(value, "beside_track", mcp::boolean_value(beside_track));
    mcp::set_member(value, "more", mcp::boolean_value(more));
    return value;
}

void FenceTools::load_settings(const json5::Value& value) {
    if (!value.is_object()) return;
    next = fence_settings_from(value, next);
    beside_track = bool_of(value.find("beside_track"), beside_track);
    more = bool_of(value.find("more"), more);
}

// ---- MCP ----------------------------------------------------------------------------

json5::Value FenceTools::describe(const ObjectKey& key) {
    const auto* object = world_->find(key);
    const auto* fence = object ? object->get<TrackFence>() : nullptr;
    if (!fence) return mcp::null_value();
    auto out = mcp::object_value({{"id", mcp::number_value(static_cast<double>(key.id))},
                                  {"name", mcp::string_value(object->name)},
                                  {"settings", fence_settings_value(*fence)}});
    const auto it = shown().find(key.id);
    const auto* line = it != shown_.end() ? it->second.line.get() : nullptr;
    mcp::set_member(out, "along_track", mcp::boolean_value(fence->points.empty()));
    if (const auto* a = object->get<track::TrackAttachment>(); a && fence->points.empty()) mcp::set_member(out, "from_axis", mcp::number_value(a->sideways));
    if (!line) return out;
    mcp::set_member(out, "length", mcp::number_value(rounded(line->length(), 0.01)));
    std::vector<json5::Value> places, gates;
    const auto put = [&](const double along) {
        auto value = place_value(line->point(along));
        mcp::set_member(value, "along", mcp::number_value(rounded(along, 0.01)));
        places.push_back(std::move(value));
    };
    put(0.0);
    for (const double c : line->corners()) put(c);
    put(line->length());
    for (const auto& g : fence->gates) gates.push_back(mcp::object_value({{"at", mcp::number_value(g.at)}, {"width", mcp::number_value(g.width)}}));
    const auto spans = track::fence_spans(*fence, *line);
    mcp::set_member(out, "points", mcp::array_value(std::move(places)));
    mcp::set_member(out, "gates", mcp::array_value(std::move(gates)));
    mcp::set_member(out, "panels", mcp::number_value(static_cast<double>(std::count_if(spans.begin(), spans.end(), [](const track::FenceSpan& s) { return !s.gate; }))));
    return out;
}

void FenceTools::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto off = [this](const bool drawing_too = false) -> std::optional<mcp::ToolResult> {
        if (!world_ || !world_->active()) return mcp::text_result("the live world is off: open the project whose built route the game shows", true);
        if (!track_scene()) return mcp::text_result("the route has no track scene", true);
        if (world_->stepping() && !(drawing_too && drawing())) return mcp::text_result("a gesture is under way in the editor: try again", true);
        return std::nullopt;
    };
    const auto place_of = [this](const json5::Value* v) -> std::optional<glm::dvec3> {
        if (!v || !v->is_object()) return std::nullopt;
        for (const char* needed : {"tile_x", "tile_z", "x", "z"})
            if (const auto* n = v->find(needed); !n || !n->is_number()) return std::nullopt;
        glm::dvec3 p{number_of(v->find("tile_x"), 0) * tile_size + number_of(v->find("x"), 0), 0.0, number_of(v->find("tile_z"), 0) * tile_size + number_of(v->find("z"), 0)};
        constexpr double farthest = 16384.0 * tile_size;
        if (!(std::abs(p.x) <= farthest) || !(std::abs(p.z) <= farthest)) return std::nullopt;
        if (const auto level = frame_->terrain ? frame_->terrain->tiles().height({p.x, p.z}) : std::nullopt) p.y = *level;
        return p;
    };
    const auto points_of = [place_of](const json5::Value* list) -> std::optional<std::vector<glm::dvec3>> {
        std::vector<glm::dvec3> out;
        if (list && list->is_array())
            for (const auto& item : list->items) {
                const auto p = place_of(&item);
                if (!p) return std::nullopt;
                out.push_back(*p);
            }
        return out;
    };
    const auto with_settings = [](std::vector<std::pair<std::string, json5::Value>> properties) {
        const auto& typed = mcp::typed_schema;
        for (auto& p : std::vector<std::pair<std::string, json5::Value>>{
                 {"kind", typed("string", "concrete (panels), sheet (corrugated), mesh (wire), railing or wall. Another kind brings its own height, step and stepped unless given.")},
                 {"height", typed("number", "m (0.3..6).")},
                 {"step", typed("number", "Between two posts, about, m (1..8).")},
                 {"stepped", typed("boolean", "On a slope each panel level, a step from the next; false: along the slope.")},
                 {"paint", typed("string", "The sheets': green, brown or grey.")},
                 {"material", typed("string", "The panels' own material from Content/ (\"Materials/x.material.json5\"); \"\": the kind's.")},
                 {"material_size", typed("number", "Metres the material's picture covers.")},
                 {"gates", typed("array", "Openings, all of them anew: {at: m along the fence, width: m}.")}})
            properties.push_back(std::move(p));
        return properties;
    };
    const auto put_gates = [](const json5::Value* list, FenceFields& fence) {
        if (!list || !list->is_array()) return;
        fence.gates.clear();
        for (const auto& item : list->items)
            fence.gates.push_back({(std::max)(0.0, number_of(item.find("at"), 0.0)), std::clamp(number_of(item.find("width"), 4.0), track::fence_gate_least, track::fence_gate_most)});
    };
    // Each call one step, "MCP: ...".
    const auto step = [this](const std::function<mcp::ToolResult()>& work) {
        world_->set_step_prefix("MCP: ");
        auto result = work();
        world_->set_step_prefix({});
        return result;
    };
    const auto told = [this](const ObjectKey& key) { return mcp::text_result(json5::write(describe(key), {.strict = true})); };

    endpoint.add_tool({
        .name = "fence_list",
        .title = "The fences",
        .description = "The track scene's fences (docs/editor.md, \"Fences\"): each its id, name, settings, length, its points on the ground (a "
                       "fence along the track: its two ends and how far it is from the axis), gates and how many panels. With id: that one alone.",
        .input_schema = object_schema({{"id", typed_schema("integer", "One fence.")}}, {}),
        .call =
            [this, off](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off(true)) return reply(std::move(*refused));
                std::vector<json5::Value> out;
                const auto* id = args.find("id");
                for (const auto* object : track_scene()->ordered())
                    if (track::is_fence_object(*object) && (!id || !id->is_number() || object->id() == static_cast<scene::ObjectId>(id->number)))
                        out.push_back(describe({SceneKey::track_scene(), object->id()}));
                if (id && out.empty()) return reply(mcp::text_result("no such fence", true));
                reply(mcp::text_result(json5::write(mcp::object_value({{"fences", mcp::array_value(std::move(out))}}), {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "fence_draw",
        .title = "Build a fence",
        .description = "A fence by its points, or along the track (from, to: beside it, as far from its axis and on that side of it as `from`), "
                       "one step of the undo, one object, its posts on the ground (on a road or a platform where it crosses one). Settings left "
                       "out: the Fill window's. preview true: shown in the picture as being drawn and left so till fence_finish.",
        .input_schema = object_schema(with_settings({{"points", typed_schema("array", "Two at least, each a route place {tile_x, tile_z, x, z}: x metres east and z north of the tile's centre.")},
                                                     {"from", typed_schema("object", "Along the track: a place beside it where the fence begins.")},
                                                     {"to", typed_schema("object", "Along the track: a place near where it ends.")},
                                                     {"preview", typed_schema("boolean", "Shown as being drawn.")}}),
                                      {}),
        .changes = true,
        .call =
            [this, off, place_of, points_of, put_gates, step, told](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                const auto points = points_of(args.find("points"));
                const auto from = place_of(args.find("from")), to = place_of(args.find("to"));
                const bool along = from && to;
                if (!points || (!along && points->size() < 2)) return reply(mcp::text_result("points: two at least, each {tile_x, tile_z, x, z}, on the map; or from and to beside the track", true));
                auto settings = fence_settings_from(args, next);
                put_gates(args.find("gates"), settings);
                reply(step([&] {
                    std::string error;
                    std::optional<ObjectKey> key;
                    if (bool_of(args.find("preview"), false)) {
                        if (!on_) return mcp::text_result("set_tool fill, fill_mode fence first: it is shown as being drawn", true);
                        const auto was = std::exchange(next, settings);
                        const bool beside = std::exchange(beside_track, along);
                        if (begin(along ? *from : points->front(), false)) {
                            key = draft_->key;
                            if (along) move_to(*to, false);
                            else
                                for (std::size_t i = 1; i < points->size(); ++i) add_point((*points)[i], false);
                        } else {
                            error = result_.empty() ? std::string("not begun") : result_;
                        }
                        next = was;
                        beside_track = beside;
                    } else {
                        key = along ? draw_along(*from, *to, settings, error) : draw(*points, settings, error);
                    }
                    return key ? told(*key) : mcp::text_result(error, true);
                }));
            },
    });

    endpoint.add_tool({
        .name = "fence_finish",
        .title = "End the fence being drawn",
        .description = "The fence fence_draw shows as a preview (or the person is drawing): kept as it is shown, or dropped.",
        .input_schema = object_schema({{"keep", typed_schema("boolean", "false: dropped.")}}, {"keep"}),
        .changes = true,
        .call =
            [this, step, told](const json5::Value& args, const mcp::Reply& reply) {
                if (!drawing()) return reply(mcp::text_result("no fence is being drawn", true));
                if (!bool_of(args.find("keep"), false)) {
                    drop();
                    return reply(mcp::text_result("dropped"));
                }
                const auto key = draft_->key;
                reply(step([&] { return finish() ? told(key) : mcp::text_result("too short", true); }));
            },
    });

    endpoint.add_tool({
        .name = "fence_set",
        .title = "Change a fence",
        .description = "A fence's settings, its points anew, its gates, how far it stands from the track, its ends along it: one step of the undo each.",
        .input_schema = object_schema(with_settings({{"id", typed_schema("integer", "The fence.")},
                                                     {"points", typed_schema("array", "Its points anew (a fence by points), each {tile_x, tile_z, x, z}.")},
                                                     {"from_axis", typed_schema("number", "Along the track: m from its axis (2..40).")},
                                                     {"first", typed_schema("object", "Along the track: where it is to begin.")},
                                                     {"last", typed_schema("object", "Along the track: where it is to end.")}}),
                                      {"id"}),
        .changes = true,
        .call =
            [this, off, place_of, points_of, put_gates, step, told](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(number_of(args.find("id"), 0))};
                const auto* object = world_->find(key);
                if (!object || !track::is_fence_object(*object)) return reply(mcp::text_result("no such fence", true));
                const auto points = points_of(args.find("points"));
                if (!points || (args.find("points") && points->size() < 2)) return reply(mcp::text_result("points: two at least, each {tile_x, tile_z, x, z}, on the map", true));
                reply(step([&]() -> mcp::ToolResult {
                    const bool by_points = !object->get<TrackFence>()->points.empty();
                    if (!points->empty() && !by_points) return mcp::text_result("this fence goes along the track: first, last, from_axis", true);
                    FenceFields fields = fence_settings_from(args, *object->get<TrackFence>());
                    put_gates(args.find("gates"), fields);
                    if (!points->empty()) {
                        fields.points.clear();
                        for (const auto& p : *points) fields.points.push_back({to_object(*object, p)});
                    }
                    if (!(fields == *object->get<TrackFence>()))
                        if (const auto error = change(key, [&](FenceFields& f) { f = fields; }, tr("Change a fence")); !error.empty()) return mcp::text_result(error, true);
                    if (const auto* from_axis = args.find("from_axis"); from_axis && from_axis->is_number() && !by_points) {
                        if (!hold(key, Draft::What::set, tr("Change a fence"))) return mcp::text_result(result_, true);
                        auto* changing = world_->find(key);
                        changing->get<track::TrackAttachment>()->sideways = std::clamp(from_axis->number, nearest_track, farthest_track);
                        (void)track::follow_track(*changing, world_->track_pieces());
                        if (!finish()) return mcp::text_result("not changed", true);
                    }
                    for (const bool last : {false, true})
                        if (const auto to = place_of(args.find(last ? "last" : "first"))) {
                            if (!grab_end(key, last)) return mcp::text_result("its end is not to be moved: it is on no track, or fixed", true);
                            move_to(*to, false);
                            if (!finish()) return mcp::text_result("not moved", true);
                        }
                    return told(key);
                }));
            },
    });
}

} // namespace openrts::editor
