// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "platform_tools.hpp"

#include "fill_tools.hpp"
#include "fill_ui.hpp"
#include "material_library.hpp"
#include "road_tools.hpp"
#include "terrain_tools.hpp"
#include "track_object_common.hpp"

#include <openrts/scene/components.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/track/catenary.hpp>
#include <openrts/track/chainage.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <limits>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace openrts::editor {

namespace json5 = core::json5;
using namespace objects_common;
using namespace fill_ui;
using track::PlatformEnd;
using track::PlatformFields;
using track::PlatformLine;
using track::PlatformSide;
using track::PlatformSurface;
using track::PlatformThing;
using track::PlatformWall;
using track::TrackPlatform;
using track::TrackPlatformBody;
using ui::tr;
using ui::trf;

namespace {

constexpr ImU32 colour_platform = IM_COL32(255, 200, 90, 235);
constexpr ImU32 colour_hover = IM_COL32(255, 255, 255, 150);
constexpr ImU32 colour_edge = IM_COL32(8, 14, 22, 170);
constexpr float grab_pixels = 10.0f;
constexpr float drag_pixels = 4.0f;
constexpr double shortest = 3.0;       // m
constexpr double railing_from = 0.5;   // m over the heads a platform is railed at
constexpr double farthest_drawn = 3000.0;
constexpr double on_track = 0.4;       // m: nearer the axis the mouse is on neither side

[[nodiscard]] glm::dvec2 plan_of(const glm::dvec3& p) noexcept { return {p.x, p.z}; }
[[nodiscard]] double rounded(const double v, const double to) { return std::round(v / to) * to; }
[[nodiscard]] float apart(const ImVec2 a, const ImVec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }
[[nodiscard]] PlatformSide other(const PlatformSide side) { return side == PlatformSide::right ? PlatformSide::left : PlatformSide::right; }
[[nodiscard]] track::TrackSide track_side(const PlatformSide side) { return side == PlatformSide::right ? track::TrackSide::right : track::TrackSide::left; }

template <typename T, std::size_t n>
using Words = std::array<std::pair<const char*, T>, n>;
constexpr Words<PlatformSurface, 3> surface_words{{{"asphalt", PlatformSurface::asphalt}, {"paving", PlatformSurface::paving}, {"slabs", PlatformSurface::slabs}}};
constexpr Words<PlatformWall, 2> wall_words{{{"wall", PlatformWall::solid}, {"posts", PlatformWall::posts}}};
constexpr Words<PlatformEnd, 3> end_words{{{"ramp", PlatformEnd::ramp}, {"stairs", PlatformEnd::stairs}, {"wall", PlatformEnd::wall}}};
constexpr Words<PlatformSide, 2> side_words{{{"right", PlatformSide::right}, {"left", PlatformSide::left}}};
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

[[nodiscard]] json5::Value things_value(const std::vector<PlatformThing>& things) {
    std::vector<json5::Value> out;
    for (const auto& t : things)
        out.push_back(mcp::object_value({{"model", mcp::string_value(t.model.path)},
                                         {"step", mcp::number_value(t.step)},
                                         {"first", mcp::number_value(t.first)},
                                         {"back", mcp::number_value(t.back)},
                                         {"turn", mcp::number_value(t.turn)}}));
    return mcp::array_value(std::move(out));
}

} // namespace

json5::Value platform_settings_value(const PlatformFields& p) {
    return mcp::object_value({{"height", mcp::number_value(p.height)},
                              {"width", mcp::number_value(p.width)},
                              {"surface", mcp::string_value(word_of(surface_words, p.surface))},
                              {"island", mcp::boolean_value(p.island)},
                              {"wall", mcp::string_value(word_of(wall_words, p.wall))},
                              {"start", mcp::string_value(word_of(end_words, p.start))},
                              {"end", mcp::string_value(word_of(end_words, p.end))},
                              {"railing", mcp::boolean_value(p.railing)},
                              {"warning", mcp::boolean_value(p.warning)},
                              {"edge", mcp::number_value(p.edge)},
                              {"material", mcp::string_value(p.material.path)},
                              {"material_size", mcp::number_value(p.material_size)},
                              {"things", things_value(p.things)}});
}

PlatformFields platform_settings_from(const json5::Value& v, PlatformFields base) {
    if (const auto* height = v.find("height"); height && height->is_number()) {
        base.height = std::clamp(height->number, track::platform_height_least, track::platform_height_most);
        base.railing = base.height >= railing_from;
    }
    base.width = std::clamp(number_of(v.find("width"), base.width), track::platform_width_least, track::platform_width_most);
    base.surface = of_word(surface_words, string_of(v.find("surface")), base.surface);
    base.island = bool_of(v.find("island"), base.island);
    base.wall = of_word(wall_words, string_of(v.find("wall")), base.wall);
    base.start = of_word(end_words, string_of(v.find("start")), base.start);
    base.end = of_word(end_words, string_of(v.find("end")), base.end);
    base.railing = bool_of(v.find("railing"), base.railing);
    base.warning = bool_of(v.find("warning"), base.warning);
    base.edge = std::clamp(number_of(v.find("edge"), base.edge), 0.0, 10.0);
    base.material.path = string_of(v.find("material"), base.material.path);
    base.material_size = std::clamp(number_of(v.find("material_size"), base.material_size), 0.1, 100.0);
    if (const auto* things = v.find("things"); things && things->is_array()) {
        base.things.clear();
        for (const auto& item : things->items) {
            PlatformThing t;
            t.model.path = string_of(item.find("model"));
            t.step = std::clamp(number_of(item.find("step"), t.step), 0.5, 1000.0);
            t.first = std::clamp(number_of(item.find("first"), t.first), 0.0, 5000.0);
            t.back = std::clamp(number_of(item.find("back"), t.back), 0.0, track::platform_width_most);
            t.turn = std::clamp(number_of(item.find("turn"), t.turn), -360.0, 360.0);
            if (!t.model.path.empty()) base.things.push_back(std::move(t));
        }
    }
    return base;
}

PlatformTools::PlatformTools(RoadTools& roads) : roads_(roads) { roads_.set_platforms(this); }
PlatformTools::~PlatformTools() { roads_.set_platforms(nullptr); }

// ---- What it works on -------------------------------------------------------

scene::Scene* PlatformTools::track_scene() { return world_ && world_->active() ? world_->scene(SceneKey::track_scene()) : nullptr; }

void PlatformTools::update(const FillFrame& frame, const bool on) {
    frame_ = &frame;
    World* world = frame.world && frame.terrain ? frame.world : nullptr;
    const void* route = world && world->active() ? world->content() : nullptr;
    if (world != world_ || route != route_) {
        world_ = world;
        route_ = route;
        draft_.reset();
        grab_.reset();
        shown_.clear();
        beds_.clear();
        shown_seen_ = ~0ull;
        thing_open_ = -1;
    }
    on_ = on;
    if (!world_ || !world_->active()) return;
    // The step ended by another (the project closed): nothing goes on.
    if (draft_ && !world_->stepping()) {
        draft_.reset();
        roads_.try_platform(std::nullopt);
    }
    if (!on && draft_ && draft_->what != Draft::What::set) (void)finish();
    if (!on) grab_.reset();
    if (draft_ && draft_->stale) lay_draft(false);
}

void PlatformTools::changed() { world_->changed(SceneKey::track_scene()); }

const std::map<scene::ObjectId, PlatformTools::Shown>& PlatformTools::shown() {
    const auto revision = world_ && world_->active() ? world_->track_revision() : 0;
    if (revision == shown_seen_) return shown_;
    shown_seen_ = revision;
    std::map<scene::ObjectId, Shown> now;
    beds_.clear();
    if (auto* s = track_scene()) {
        const track::PieceSource pieces = world_->track_pieces();
        const track::PlatformScene scene(*s, pieces);
        for (const auto* object : s->ordered()) {
            const auto* body = object->get<TrackPlatformBody>();
            if (!body || object->parent()) continue;
            Shown one{*body, std::make_shared<const PlatformLine>(*object, scene), nullptr};
            if (!one.line->ok()) one.line = nullptr;
            const auto was = shown_.find(object->id());
            if (one.line && was != shown_.end() && was->second.shape && was->second.line->key() == one.line->key() && was->second.line->length() == one.line->length()
                && was->second.fields == one.fields) {
                one.line = was->second.line;
                one.shape = was->second.shape;
            } else if (one.line) {
                one.shape = std::make_shared<const track::PlatformShape>(one.fields, one.line);
            }
            if (one.line && object->active_in_hierarchy()) beds_.push_back({object->id(), one.line, one.shape->first(), one.shape->last()});
            now.emplace(object->id(), std::move(one));
        }
    }
    shown_ = std::move(now);
    return shown_;
}

const std::vector<PlatformBed>& PlatformTools::beds() {
    (void)shown();
    return beds_;
}

std::optional<double> PlatformTools::surface_at(const double x, const double z) {
    std::optional<double> best;
    for (const auto& [_, one] : shown())
        if (one.shape)
            if (const auto y = one.shape->surface_at({x, z}); y && (!best || *y > *best)) best = y;
    return best;
}

std::optional<ObjectKey> PlatformTools::platform_at(const glm::dvec2& place, const double reach) {
    std::optional<ObjectKey> best;
    double nearest = reach + 1e-6;
    for (const auto& [id, one] : shown()) {
        if (!one.shape) continue;
        const ObjectKey key{SceneKey::track_scene(), id};
        if (one.shape->surface_at(place)) return key;
        if (reach <= 0.0) continue;
        const int parts = (std::max)(1, static_cast<int>(one.line->length() / 2.0));
        for (int i = 0; i <= parts; ++i) {
            const auto at = one.line->at(one.line->length() * i / parts);
            const auto off = place - plan_of(at.edge);
            const double along = std::abs(glm::dot(off, track::ahead(at.heading))), back = glm::dot(off, at.back);
            const double away = std::hypot((std::max)(along - 1.0, 0.0), (std::max)({-back, back - at.width, 0.0}));
            if (away < nearest) nearest = away, best = key;
        }
    }
    return best;
}

std::optional<ObjectKey> PlatformTools::chosen() {
    if (!world_ || !world_->active()) return std::nullopt;
    const auto& choice = world_->choice();
    for (auto it = choice.rbegin(); it != choice.rend(); ++it)
        if (it->scene.track)
            if (const auto* object = world_->find(*it); object && track::is_platform_body(*object)) return *it;
    return std::nullopt;
}

std::optional<track::TrackPlaceFound> PlatformTools::track_under(const glm::dvec3& place) {
    return track::nearest_track_place(roads_.tracks(), place, (std::max)(6.0, metres_per_pixel_ * 24.0));
}

// ---- A platform under way ------------------------------------------------------

std::string PlatformTools::title_of(const scene::Object& object) const {
    const auto* p = object.get<TrackPlatform>();
    if (!p) return tr("Platform");
    const auto title = p->station.empty() ? p->name : p->name.empty() ? p->station : p->station + ": " + p->name;
    return title.empty() ? std::string(tr("Platform")) : title;
}

bool PlatformTools::begin(const glm::dvec3& place) {
    auto* s = track_scene();
    if (!s || draft_ || world_->stepping()) return false;
    result_.clear();
    const auto found = track_under(place);
    if (!found) {
        result_ = tr("A platform begins on a track.");
        return false;
    }
    const auto key = world_->make_object(SceneKey::track_scene(), tr("Platform"));
    auto* object = key ? world_->find(*key) : nullptr;
    if (!object) return false;
    auto& attachment = object->add<track::TrackAttachment>();
    attachment.track = reflect::ObjectRef{found->track};
    attachment.path = found->path;
    attachment.distance = rounded(found->distance, 0.1);
    auto& platform = object->add<TrackPlatform>();
    platform.name = next_name;
    platform.station = next_station;
    platform.length = 0.0;
    object->add<TrackPlatformBody>() = next;
    object->name = title_of(*object);
    draft_ = Draft{.key = *key, .made = true, .step = tr("Build a platform")};
    draft_->way = TrackWay(*s, world_->track_pieces(), track::spot_of(attachment), false, true);
    const double aside = glm::dot(plan_of(place) - plan_of(found->pose.position), track::right(found->pose.heading));
    draft_->side = aside < 0.0 ? PlatformSide::left : PlatformSide::right;
    world_->hold_step([this] { (void)finish(); });
    put_draft();
    return true;
}

void PlatformTools::move_to(const glm::dvec3& place, const bool whole) {
    if (!draft_ || draft_->what == Draft::What::set) return;
    auto* object = world_->find(draft_->key);
    if (!object) return;
    const auto here = plan_of(place);
    if (draft_->what == Draft::What::width) {
        const auto it = shown().find(draft_->key.id);
        if (it == shown_.end() || !it->second.line) return;
        const auto& line = *it->second.line;
        double best = std::numeric_limits<double>::infinity(), width = 0.0;
        for (double s = 0.0; s <= line.length(); s += 1.0) {
            const auto at = line.at(s);
            const auto off = here - plan_of(at.edge);
            const double along = std::abs(glm::dot(off, track::ahead(at.heading)));
            if (along < best) best = along, width = glm::dot(off, at.back);
        }
        auto& body = *object->get<TrackPlatformBody>();
        width = std::clamp(rounded(width, whole ? 0.1 : 0.01), track::platform_width_least, track::platform_width_most);
        if (width == body.width && !body.island) return;
        body.width = width;
        body.island = false;
        changed();
        draft_->stale = true;
        return;
    }
    // The nearest place of the way, either way from where it begins.
    auto [along, aside] = draft_->way.nearest(here);
    if (whole) along = rounded(along, 1.0);
    if (!draft_->way.back) along = (std::max)(along, shortest);
    bool moved = along != draft_->along;
    draft_->along = along;
    if (draft_->what == Draft::What::draw && std::abs(aside) > on_track) {
        const auto side = aside < 0.0 ? PlatformSide::left : PlatformSide::right;
        moved = moved || side != draft_->side;
        draft_->side = side;
    }
    if (moved) put_draft();
}

void PlatformTools::put_draft() {
    auto* object = world_->find(draft_->key);
    auto* attachment = object ? object->get<track::TrackAttachment>() : nullptr;
    auto* platform = object ? object->get<TrackPlatform>() : nullptr;
    auto* body = object ? object->get<TrackPlatformBody>() : nullptr;
    if (!attachment || !platform || !body) return;
    const auto& way = draft_->way;
    const track::PieceSource pieces = world_->track_pieces();
    const double length = std::abs(draft_->along);
    if (draft_->what == Draft::What::first) {
        // Its last end stays: the way runs back from there.
        const auto at = track::walk_track(*track_scene(), pieces, way.spot, way.reversed, length);
        attachment->track = reflect::ObjectRef{at.spot.track};
        attachment->path = at.spot.path;
        attachment->distance = at.spot.distance;
        attachment->reversed = !at.reversed;
        platform->length = at.walked;
    } else {
        const bool behind = draft_->along < 0.0;
        attachment->track = reflect::ObjectRef{way.spot.track};
        attachment->path = way.spot.path;
        attachment->distance = way.spot.distance;
        attachment->reversed = way.reversed != behind;
        platform->length = length;
        if (draft_->what == Draft::What::draw) {
            body->side = behind ? other(draft_->side) : draft_->side;
            fit_island(*object, next.island);
        }
    }
    attachment->side = track_side(body->side);
    (void)track::follow_track(*object, pieces);
    changed();
    draft_->stale = true;
}

// An island where the next track is too near for its width along most of
// it, and leaves room for one.
void PlatformTools::fit_island(scene::Object& object, const bool wanted) {
    auto& body = *object.get<TrackPlatformBody>();
    body.island = true;
    const track::PieceSource pieces = world_->track_pieces();
    const PlatformLine line(object, track::PlatformScene(*track_scene(), pieces));
    if (!line.ok() || line.alone()) {
        body.island = wanted && line.ok() && line.length() < shortest;
        return;
    }
    if (wanted) return;
    int tight = 0, all = 0;
    for (double s = 0.0; s <= line.length(); s += (std::max)(2.0, line.length() / 40.0)) {
        ++all;
        tight += line.at(s).width < body.width + 0.05 ? 1 : 0;
    }
    body.island = tight * 2 > all;
}

void PlatformTools::lay_draft(const bool now) {
    if (!draft_) return;
    const auto began = std::chrono::steady_clock::now();
    if (!now && began - laid_at_ < took_ * 2) return;
    draft_->stale = false;
    roads_.try_platform(draft_->key.id);
    laid_at_ = std::chrono::steady_clock::now();
    took_ = laid_at_ - began;
}

bool PlatformTools::finish() {
    if (!draft_ || !world_) return false;
    const auto draft = std::move(*draft_);
    draft_.reset();
    roads_.try_platform(std::nullopt);
    auto* object = world_->find(draft.key);
    const auto* platform = object ? object->get<TrackPlatform>() : nullptr;
    if (!platform || (draft.what != Draft::What::set && platform->length < shortest)) {
        world_->cancel();
        if (draft.made) result_ = tr("Too short for a platform.");
        return false;
    }
    if (draft.made) {
        object->name = title_of(*object);
        changed();
    }
    world_->commit(draft.step);
    if (draft.made) world_->choose(std::span(&draft.key, 1));
    result_.clear();
    return true;
}

void PlatformTools::drop() {
    if (!draft_) return;
    draft_.reset();
    roads_.try_platform(std::nullopt);
    world_->cancel();
}

bool PlatformTools::hold(const ObjectKey& key, const Draft::What what, const std::string& step) {
    auto* object = world_ && world_->active() && key.scene.track ? world_->find(key) : nullptr;
    if (!object || !track::is_platform_body(*object) || draft_ || world_->stepping()) return false;
    if (const auto why = world_->why_fixed(key); !why.empty()) {
        result_ = why;
        return false;
    }
    world_->touch(key);
    draft_ = Draft{.key = key, .what = what, .step = step};
    world_->hold_step([this] { (void)finish(); });
    return true;
}

bool PlatformTools::grab_end(const ObjectKey& key, const bool last) {
    auto* object = world_ && world_->active() ? world_->find(key) : nullptr;
    const auto* attachment = object ? object->get<track::TrackAttachment>() : nullptr;
    const auto* platform = object ? object->get<TrackPlatform>() : nullptr;
    if (!attachment || !platform || !track_scene()->find(attachment->track.id)) return false;
    if (!hold(key, last ? Draft::What::last : Draft::What::first, tr("Move a platform's end"))) return false;
    draft_->along = platform->length;
    if (last) {
        draft_->way = TrackWay(*track_scene(), world_->track_pieces(), track::spot_of(*attachment), attachment->reversed, false);
        return true;
    }
    const auto end = track::walk_track(*track_scene(), world_->track_pieces(), track::spot_of(*attachment), attachment->reversed, platform->length);
    draft_->way = TrackWay(*track_scene(), world_->track_pieces(), end.spot, !end.reversed, false);
    draft_->along = end.walked;
    return true;
}

bool PlatformTools::grab_back(const ObjectKey& key) { return hold(key, Draft::What::width, tr("Change a platform")); }

// ---- The work ---------------------------------------------------------------------

std::optional<ObjectKey> PlatformTools::place(const glm::dvec3& from, const glm::dvec3& to, const PlatformFields& settings, std::string& error) {
    if (!track_scene()) {
        error = tr("The live world is off: open the project whose built route the game shows.");
        return std::nullopt;
    }
    if (world_->stepping()) {
        error = tr("a gesture is under way in the editor: try again");
        return std::nullopt;
    }
    const auto was = std::exchange(next, settings);
    std::optional<ObjectKey> key;
    if (begin(from)) {
        key = draft_->key;
        move_to(to, false);
        if (!finish()) key.reset();
    }
    next = was;
    if (!key) error = result_.empty() ? std::string(tr("Too short for a platform.")) : result_;
    return key;
}

std::string PlatformTools::change(const ObjectKey& key, const std::function<void(PlatformFields&)>& change, const std::string& step) {
    auto* object = world_ && world_->active() && key.scene.track ? world_->find(key) : nullptr;
    if (!object || !object->get<TrackPlatform>() || !object->get<track::TrackAttachment>()) return tr("Not a platform.");
    if (world_->stepping()) return tr("a gesture is under way in the editor: try again");
    if (const auto why = world_->why_fixed(key); !why.empty()) return why;
    world_->touch(key);
    auto* body = object->get<TrackPlatformBody>();
    if (!body) body = &object->add<TrackPlatformBody>();
    PlatformFields fields = *body;
    change(fields);
    *body = fields;
    object->get<track::TrackAttachment>()->side = track_side(fields.side);
    changed();
    world_->commit(step);
    return {};
}

std::string PlatformTools::make(const ObjectKey& key) {
    auto* object = world_ && world_->active() && key.scene.track ? world_->find(key) : nullptr;
    const auto* attachment = object ? object->get<track::TrackAttachment>() : nullptr;
    const auto* platform = object ? object->get<TrackPlatform>() : nullptr;
    if (!attachment || !platform) return tr("Not a platform.");
    if (track::is_platform_body(*object)) return {};
    if (platform->length < shortest) return tr("Too short for a platform.");
    // The side with the most room by it: no track within the platform.
    const track::PieceSource pieces = world_->track_pieces();
    const auto poses = track::track_poses(*track_scene(), pieces, track::spot_of(*attachment), attachment->reversed, 20, platform->length / 20.0);
    std::array<int, 2> taken{};
    std::array<double, 2> nearest{1e9, 1e9};
    for (const auto& pose : poses)
        for (const auto& found : track::track_places_within(roads_.tracks(), pose.position, next.width + 6.0)) {
            const double aside = glm::dot(plan_of(found.pose.position) - plan_of(pose.position), track::right(pose.heading));
            if (std::abs(aside) < 2.5) continue;
            const std::size_t side = aside < 0.0 ? 1 : 0;
            ++taken[side];
            nearest[side] = (std::min)(nearest[side], std::abs(aside));
        }
    const auto side = taken[0] == taken[1] ? (nearest[1] > nearest[0] ? PlatformSide::left : PlatformSide::right) : taken[1] < taken[0] ? PlatformSide::left : PlatformSide::right;
    if (world_->stepping()) return tr("a gesture is under way in the editor: try again");
    if (const auto why = world_->why_fixed(key); !why.empty()) return why;
    world_->touch(key);
    auto& body = object->add<TrackPlatformBody>();
    body = next;
    body.side = side;
    object->get<track::TrackAttachment>()->side = track_side(side);
    fit_island(*object, next.island);
    changed();
    world_->commit(tr("Build a platform"));
    world_->choose(std::span(&key, 1));
    return {};
}

// The track beside an island, abreast of a place along it.
std::optional<track::TrackPlaceFound> PlatformTools::second_track(const Shown& platform, const double along) {
    const auto at = platform.line->at(along);
    const auto p = plan_of(at.edge) + at.back * (at.width + track::platform_clearance(platform.fields.height));
    for (const auto& found : track::track_places_within(roads_.tracks(), {p.x, at.edge.y, p.y}, 1.5)) {
        const auto& under = platform.line->under();
        if (std::none_of(under.begin(), under.end(), [&](const PlatformLine::Under& u) { return u.track == found.track && u.path == found.path; })) return found;
    }
    return std::nullopt;
}

bool PlatformTools::wants_second(const Shown& platform) {
    if (!platform.line || !platform.fields.island || platform.line->alone()) return false;
    const auto there = second_track(platform, platform.line->length() * 0.5);
    if (!there) return false;
    // One stands there already.
    const track::PieceSource pieces = world_->track_pieces();
    for (const auto* object : track_scene()->ordered()) {
        const auto* span = object->get<TrackPlatform>();
        const auto* attachment = object->get<track::TrackAttachment>();
        if (!span || !attachment || !track_scene()->find(attachment->track.id)) continue;
        const auto step = (std::max)(span->length / 40.0, 1.0);
        for (const auto& pose : track::track_poses(*track_scene(), pieces, track::spot_of(*attachment), attachment->reversed, 40, step))
            if (glm::length(plan_of(pose.position) - plan_of(there->pose.position)) < step + 1.0) return false;
    }
    return true;
}

std::optional<ObjectKey> PlatformTools::add_second(const ObjectKey& key, std::string& error) {
    const auto it = shown().find(key.id);
    const auto* object = world_ && world_->active() ? world_->find(key) : nullptr;
    if (!object || it == shown_.end() || !it->second.line) {
        error = tr("Not a platform.");
        return std::nullopt;
    }
    if (world_->stepping()) {
        error = tr("a gesture is under way in the editor: try again");
        return std::nullopt;
    }
    const auto platform = it->second;
    const auto first = second_track(platform, 0.0), last = second_track(platform, platform.line->length());
    if (!first || !last) {
        error = tr("No track along the platform's other side.");
        return std::nullopt;
    }
    const bool against = std::cos(first->pose.heading - platform.line->at(0.0).heading) < 0.0;
    const TrackWay way(*track_scene(), world_->track_pieces(), {first->track, first->path, first->distance}, against, false);
    double length = 0.0, best = 3.0;
    for (std::size_t i = 0; i < way.onward.size(); ++i)
        if (const double away = glm::length(plan_of(way.onward[i]) - plan_of(last->pose.position)); away < best) best = away, length = static_cast<double>(i) * TrackWay::step;
    if (length < shortest) {
        error = tr("No track along the platform's other side.");
        return std::nullopt;
    }
    const auto& own = *object->get<TrackPlatform>();
    const auto made = world_->make_object(SceneKey::track_scene(), tr("Platform"));
    auto* second = made ? world_->find(*made) : nullptr;
    if (!second) {
        world_->cancel();
        error = tr("The track scene did not take a new object.");
        return std::nullopt;
    }
    auto& attachment = second->add<track::TrackAttachment>();
    attachment.track = reflect::ObjectRef{first->track};
    attachment.path = first->path;
    attachment.distance = first->distance;
    attachment.reversed = against;
    // Its platform is on the other side of it than of the first.
    attachment.side = track_side(other(platform.fields.side));
    auto& span = second->add<TrackPlatform>();
    const bool numbered = !own.name.empty() && own.name.size() < 5 && std::all_of(own.name.begin(), own.name.end(), [](const char c) { return c >= '0' && c <= '9'; });
    span.name = numbered ? std::to_string(std::stoi(own.name) + 1) : own.name + " (2)";
    span.station = own.station;
    span.min_wait = own.min_wait;
    span.passengers = own.passengers;
    span.length = length;
    second->name = title_of(*second);
    (void)track::follow_track(*second, world_->track_pieces());
    changed();
    world_->commit(tr("The platform of the other track"));
    return made;
}

// ---- The picture ------------------------------------------------------------------

std::optional<ImVec2> PlatformTools::on_screen(const glm::dvec3& route, const ImVec2 pos, const ImVec2 size) const {
    const auto& camera = frame_->frame->edit_camera;
    const glm::vec3 p(route - route_metres(camera.origin));
    const glm::mat4 projection = glm::perspective(camera.fov, camera.aspect, 0.05f, 10000.0f);
    const glm::vec4 clip = projection * camera.view * glm::vec4(p, 1.0f);
    if (clip.w <= 0.05f) return std::nullopt;
    const float x = clip.x / clip.w, y = clip.y / clip.w;
    if (std::abs(x) > 6.0f || std::abs(y) > 6.0f) return std::nullopt;
    return ImVec2{pos.x + (x + 1.0f) * 0.5f * size.x, pos.y + (1.0f - y) * 0.5f * size.y};
}

void PlatformTools::draw_outline(ImDrawList* list, const PlatformLine& line, const ImU32 colour, const float width, const ImVec2 pos, const ImVec2 size) const {
    const auto& camera = frame_->frame->edit_camera;
    const auto eye = route_metres(camera.origin) + glm::dvec3(camera.eye);
    const int parts = std::clamp(static_cast<int>(std::ceil(line.length() / 4.0)), 1, 2000);
    const auto stroke = [&](const int count, const auto& at) {
        std::optional<ImVec2> before;
        for (int i = 0; i <= count; ++i) {
            const auto place = at(i);
            const auto p = glm::length(place - eye) < farthest_drawn ? on_screen(place + glm::dvec3{0.0, 0.03, 0.0}, pos, size) : std::nullopt;
            if (p && before) list->AddLine(*before, *p, colour, width);
            before = p;
        }
    };
    stroke(parts, [&](const int i) { return line.point(line.length() * i / parts, 0.0); });
    stroke(parts, [&](const int i) {
        const double s = line.length() * i / parts;
        return line.point(s, line.at(s).width);
    });
    for (const double s : {0.0, line.length()}) stroke(1, [&](const int i) { return line.point(s, line.at(s).width * i); });
}

void PlatformTools::draw_chosen(const ImVec2 pos, const ImVec2 size) {
    if (!frame_ || !track_scene()) return;
    const auto held = on_ ? chosen() : std::nullopt;
    for (const auto& key : world_->choice()) {
        if (!key.scene.track || (held && *held == key)) continue;
        if (const auto it = shown().find(key.id); it != shown_.end() && it->second.line) draw_outline(ImGui::GetWindowDrawList(), *it->second.line, colour_platform, 2.0f, pos, size);
    }
}

void PlatformTools::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered, const std::optional<glm::dvec3>& cursor) {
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
    const bool whole = !io.KeyCtrl;
    const float dot = (std::max)(5.0f, ImGui::GetFontSize() * 0.36f);
    const auto handle = [&](const ImVec2 at, const bool lit) {
        const float r = lit ? dot * 1.35f : dot;
        list->AddCircleFilled(at, r + 1.5f, colour_edge);
        list->AddCircleFilled(at, r, lit ? colour_new : IM_COL32(255, 255, 255, 255));
        list->AddCircle(at, r, colour_platform, 0, 2.0f);
    };
    const auto words = [&](const Shown& one) {
        std::string text = trf("Length: %.0f m", one.line->length());
        const double low = one.line->narrowest(), here = one.line->at(one.line->length() * 0.5).width;
        if (one.fields.island) text += "\n" + (one.line->alone() ? std::string(tr("No track beside: as wide as set")) : trf("To the track beside: %.1f m wide", here));
        else text += "\n" + trf("Width: %.1f m", low);
        return text;
    };
    // Its handles: each end's edge, the back's middle.
    const auto grips = [&](const Shown& one) {
        const auto& line = *one.line;
        std::vector<std::pair<Grip, ImVec2>> out;
        const double middle = line.length() * 0.5;
        const std::array<std::pair<Grip, glm::dvec3>, 3> all{{{Grip::first, line.point(0.0, 0.0)}, {Grip::last, line.point(line.length(), 0.0)}, {Grip::back, line.point(middle, line.at(middle).width)}}};
        for (const auto& [grip, at] : all)
            if (const auto p = on_screen(at, pos, size); p && !(grip == Grip::back && one.fields.island && !line.alone())) out.emplace_back(grip, *p);
        return out;
    };

    // Something under way.
    if (draft_) {
        has_mouse_ = hovered;
        const bool draw = draft_->what == Draft::What::draw, set = draft_->what == Draft::What::set;
        if (cursor && !set) move_to(*cursor, whole);
        const auto it = shown().find(draft_->key.id);
        if (it != shown_.end() && it->second.line) {
            draw_outline(list, *it->second.line, colour_platform, 2.0f, pos, size);
            for (const auto& [grip, at] : grips(it->second))
                if (!draw || grip != Grip::back)
                    handle(at, (draw && grip == Grip::last) || (grip == Grip::first && draft_->what == Draft::What::first) || (grip == Grip::last && draft_->what == Draft::What::last)
                                   || (grip == Grip::back && draft_->what == Draft::What::width));
            if (!set && cursor) label_at(list, io.MousePos, words(it->second));
        } else if (draw && !draft_->way.onward.empty()) {
            if (const auto p = on_screen(draft_->way.onward.front(), pos, size)) handle(*p, true);
        }
        line_ = draw ? tr("A click ends the platform; it stands on the mouse's side of the track; Esc drops it.") : tr("Let go to keep it there; Esc puts it back.");
        list->PopClipRect();
        if (set) return;
        if (!draw) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) (void)finish();
            return;
        }
        if (hovered && cursor && !io.KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && std::abs(draft_->along) >= shortest) (void)finish();
        return;
    }

    // The chosen platform's handles; what the mouse is over.
    const auto active = chosen();
    const auto& all = shown();
    auto over = Grip::none;
    if (active)
        if (const auto it = all.find(active->id); it != all.end() && it->second.line) {
            draw_outline(list, *it->second.line, colour_platform, 2.5f, pos, size);
            const auto places = grips(it->second);
            float nearest = grab_pixels + dot;
            for (const auto& [grip, at] : places)
                if (hovered && apart(at, io.MousePos) < nearest) nearest = apart(at, io.MousePos), over = grip;
            for (const auto& [grip, at] : places) handle(at, over == grip);
        }
    std::optional<ObjectKey> under;
    if (cursor && hovered && over == Grip::none) {
        SurfaceHit at{};
        const auto tile = [](const double v) { return static_cast<std::int32_t>(std::floor((v + tile_size * 0.5) / tile_size)); };
        at.place.tile_x = tile(cursor->x), at.place.tile_z = tile(cursor->z);
        at.place.x = cursor->x - at.place.tile_x * tile_size, at.place.y = cursor->y, at.place.z = cursor->z - at.place.tile_z * tile_size;
        roads_.raise_to_surface(at, camera);
        const auto top = route_metres(at.place);
        under = platform_at(plan_of(top));
    }
    if (under && (!active || !(*under == *active)))
        if (const auto it = all.find(under->id); it != all.end()) draw_outline(list, *it->second.line, colour_hover, 2.0f, pos, size);
    // Where one would begin: its place on the track, the side it would stand on.
    std::optional<track::TrackPlaceFound> found;
    if (cursor && hovered && over == Grip::none && !under) {
        found = track_under(*cursor);
        if (found) {
            const auto right = track::right(found->pose.heading), ahead = track::ahead(found->pose.heading);
            const double side = glm::dot(plan_of(*cursor) - plan_of(found->pose.position), right) < 0.0 ? -1.0 : 1.0;
            const double edge = next.edge > 0.0 ? next.edge : track::platform_clearance(next.height);
            const auto at = [&](const double along, const double back) {
                const auto p = plan_of(found->pose.position) + ahead * along + right * (side * back);
                return on_screen({p.x, found->pose.position.y + 0.3, p.y}, pos, size);
            };
            std::array<ImVec2, 4> corners{};
            bool whole_shown = true;
            const std::array<std::pair<double, double>, 4> places{{{-6.0, edge}, {6.0, edge}, {6.0, edge + next.width}, {-6.0, edge + next.width}}};
            for (std::size_t i = 0; i < 4; ++i)
                if (const auto p = at(places[i].first, places[i].second)) corners[i] = *p;
                else whole_shown = false;
            if (whole_shown) {
                list->AddConvexPolyFilled(corners.data(), 4, IM_COL32(255, 200, 90, 50));
                list->AddPolyline(corners.data(), 4, colour_platform, ImDrawFlags_Closed, 1.5f);
            }
            if (const auto p = on_screen(found->pose.position + glm::dvec3{0.0, 0.3, 0.0}, pos, size)) handle(*p, false);
        }
    }
    list->PopClipRect();

    if (over == Grip::back) line_ = tr("Drag to make it wider or narrower.");
    else if (over != Grip::none) line_ = tr("Drag the platform's end along the track.");
    else if (under) line_ = active && *under == *active ? std::string() : std::string(tr("Click chooses this platform."));
    else if (found) line_ = tr("Click where the platform begins, on the side it stands.");
    else line_ = result_.empty() ? std::string(tr("Point at a track.")) : result_;

    if (grab_) {
        has_mouse_ = true;
        const auto held = *grab_;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || !active) {
            grab_.reset();
            return;
        }
        if (apart(io.MousePos, held.from) < drag_pixels) return;
        grab_.reset();
        if (held.grip == Grip::back) (void)grab_back(*active);
        else (void)grab_end(*active, held.grip == Grip::last);
        return;
    }
    if (!hovered || io.KeyAlt || !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return;
    has_mouse_ = true;
    if (over != Grip::none) grab_ = Grab{over, io.MousePos};
    else if (under) world_->choose(std::span(&*under, 1));
    else if (cursor) (void)begin(*cursor);
}

bool PlatformTools::take_material(const ImVec2 pos, const ImVec2 size, const std::optional<glm::dvec3>& cursor) {
    if (!world_ || !world_->active() || !cursor || world_->stepping() || size.x < 1.0f) return false;
    const auto* dragged = ImGui::GetDragDropPayload();
    if (!dragged || !dragged->IsDataType(material_payload)) return false;
    const auto under = platform_at(plan_of(*cursor));
    if (!under) return false;
    bool taken = false;
    if (ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload(material_payload, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
            taken = true;
            auto* list = ImGui::GetWindowDrawList();
            list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
            if (const auto it = shown().find(under->id); it != shown_.end() && it->second.line) draw_outline(list, *it->second.line, colour_new, 3.0f, pos, size);
            list->PopClipRect();
            if (payload->IsDelivery()) {
                const std::string source(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
                result_ = change(*under, [&](PlatformFields& p) { p.material.path = source; }, tr("A platform's material"));
                world_->choose(std::span(&*under, 1));
            }
        }
        ImGui::EndDragDropTarget();
    }
    return taken;
}

void PlatformTools::shortcuts() {
    if (!drawing()) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) (void)finish();
    else if (ImGui::IsKeyPressed(ImGuiKey_Backspace, false) || ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) drop();
}

bool PlatformTools::escape() {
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

bool PlatformTools::things_ui(PlatformFields& s) {
    bool changed = false;
    ui::wrapped_text(tr("Lamps, benches, bins"));
    int remove = -1;
    for (int i = 0; i < static_cast<int>(s.things.size()); ++i) {
        auto& t = s.things[static_cast<std::size_t>(i)];
        ImGui::PushID(i);
        if (ImGui::BeginChild("##thing", {0.0f, 0.0f}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
            ui::wrapped_text(file_name(t.model.path).c_str());
            const bool open = thing_open_ == i;
            ui::wrapped_hint(trf("Every %.0f m", t.step).c_str());
            if (ImGui::Button(open ? tr("Less##thing") : tr("Change##thing"))) thing_open_ = open ? -1 : i;
            const char* away = tr("Remove##thing");
            ui::same_line_for(away);
            if (ImGui::Button(away)) remove = i;
            if (open) {
                changed |= float_row(tr("Every, m"), "##thing_step", t.step, 1.0f, 200.0f, "%.0f", true);
                changed |= float_row(tr("The first one at, m"), "##thing_first", t.first, 0.0f, 200.0f, "%.0f");
                changed |= float_row(tr("From the edge, m (0: at the back)"), "##thing_back", t.back, 0.0f, 15.0f, "%.1f");
                changed |= float_row(tr("Turned by"), "##thing_turn", t.turn, -180.0f, 180.0f, "%.0f\xC2\xB0");
            }
        }
        ImGui::EndChild();
        ImGui::PopID();
    }
    if (remove >= 0) {
        s.things.erase(s.things.begin() + remove);
        thing_open_ = -1;
        changed = true;
    }
    if (ImGui::BeginChild("##things_drop", {0.0f, ImGui::GetFrameHeight() * 1.8f}, ImGuiChildFlags_Borders)) ui::wrapped_hint(tr("Drag a model here from the Assets window"));
    ImGui::EndChild();
    if (ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload("OPENRTS_ASSET")) {
            PlatformThing t;
            t.model.path.assign(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
            s.things.push_back(std::move(t));
            thing_open_ = static_cast<int>(s.things.size()) - 1;
            changed = true;
        }
        if (ImGui::AcceptDragDropPayload("OPENRTS_PREFAB")) result_ = tr("Models go here. A prefab goes into a row: it stands on the platform.");
        ImGui::EndDragDropTarget();
    }
    return changed;
}

// The form's main rows, then "More"; true when something was changed.
bool PlatformTools::settings_ui(PlatformFields& s, const Shown* platform) {
    bool changed = false;
    const std::string low = trf("Low, %d mm", 200), middle = trf("Middle, %d mm", 550), high = trf("High, %d mm", 1100);
    const char* heights[] = {low.c_str(), middle.c_str(), high.c_str()};
    constexpr std::array<double, 3> of{track::platform_low, track::platform_middle, track::platform_high};
    int height = -1;
    for (int i = 0; i < 3; ++i)
        if (std::abs(s.height - of[static_cast<std::size_t>(i)]) < 0.005) height = i;
    ui::wrapped_text(tr("Height over the rails"));
    if (choice_buttons(heights, 3, height)) {
        s.height = of[static_cast<std::size_t>(height)];
        s.railing = s.height >= railing_from;
        changed = true;
    }
    if (platform && platform->line && platform->fields.island && !platform->line->alone())
        ui::wrapped_text(trf("To the track beside: %.1f m wide", platform->line->at(platform->line->length() * 0.5).width).c_str());
    else changed |= float_row(tr("Width"), "##platform_width", s.width, static_cast<float>(track::platform_width_least), 12.0f, tr("%.1f m"));
    changed |= ImGui::Checkbox(tr("An island, to the track beside"), &s.island);
    const char* surfaces[] = {tr("Asphalt"), tr("Paving"), tr("Slabs")};
    int surface = static_cast<int>(s.surface);
    ui::wrapped_text(tr("Surface"));
    if (choice_buttons(surfaces, 3, surface)) {
        s.surface = static_cast<PlatformSurface>(surface);
        changed = true;
    }
    ImGui::Spacing();
    ImGui::SetNextItemOpen(more, ImGuiCond_Once);
    more = ImGui::CollapsingHeader(tr("More##platform"));
    if (!more) return changed;
    changed |= things_ui(s);
    ImGui::Spacing();
    changed |= ImGui::Checkbox(tr("Railing at the back"), &s.railing);
    changed |= ImGui::Checkbox(tr("Yellow line and tactile paving"), &s.warning);
    const char* walls[] = {tr("Wall"), tr("Posts")};
    int wall = static_cast<int>(s.wall);
    ui::wrapped_text(tr("Under the edge"));
    if (choice_buttons(walls, 2, wall)) {
        s.wall = static_cast<PlatformWall>(wall);
        changed = true;
    }
    const auto end_row = [&](const char* label, const char* id, PlatformEnd& end) {
        const char* ends[] = {tr("Ramp##end"), tr("Stairs##end"), tr("Wall##end")};
        int value = static_cast<int>(end);
        ImGui::PushID(id);
        ui::wrapped_text(label);
        if (choice_buttons(ends, 3, value)) {
            end = static_cast<PlatformEnd>(value);
            changed = true;
        }
        ImGui::PopID();
    };
    end_row(tr("Where it begins"), "start", s.start);
    end_row(tr("Where it ends"), "end", s.end);
    changed |= float_row(tr("Another height over the rails"), "##platform_height", s.height, 0.0f, static_cast<float>(track::platform_height_most), tr("%.2f m"));
    bool own = s.edge > 0.0;
    if (ImGui::Checkbox(tr("Its own distance from the track"), &own)) {
        s.edge = own ? track::platform_clearance(s.height) : 0.0;
        changed = true;
    }
    if (own) changed |= float_row(tr("Edge from the track's axis"), "##platform_edge", s.edge, 1.4f, 4.0f, tr("%.3f m"));
    else ui::wrapped_hint(trf("Edge from the track's axis: %.3f m, more in a curve", track::platform_clearance(s.height)).c_str());
    // Its own material: dropped here, or on the platform.
    const std::string material = s.material.path.empty() ? std::string(tr("Its own material: drag one here")) : file_name(s.material.path);
    if (ImGui::BeginChild("##platform_material", {0.0f, ImGui::GetFrameHeight() * 1.6f}, ImGuiChildFlags_Borders)) ui::wrapped_text(material.c_str());
    ImGui::EndChild();
    if (ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload(material_payload)) {
            s.material.path.assign(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
            changed = true;
        }
        ImGui::EndDragDropTarget();
    }
    if (!s.material.path.empty()) {
        if (ImGui::Button(tr("Remove##platform_material"))) {
            s.material.path.clear();
            changed = true;
        }
        changed |= float_row(tr("Its picture covers"), "##platform_material_size", s.material_size, 0.5f, 20.0f, tr("%.1f m"), true);
    }
    return changed;
}

bool PlatformTools::names_ui(scene::Object* object) {
    auto* platform = object ? object->get<TrackPlatform>() : nullptr;
    std::string name = platform ? platform->name : next_name, station = platform ? platform->station : next_station;
    const bool changed = text_row(tr("The station"), "##platform_station", station) | text_row(tr("The platform's name"), "##platform_name", name);
    if (!changed) return false;
    next_station = station;
    if (!platform) {
        next_name = name;
        return false;
    }
    const ObjectKey key{SceneKey::track_scene(), object->id()};
    if (draft_ ? !(draft_->key == key) : world_->stepping()) return false;
    if (!draft_) {
        if (const auto why = world_->why_fixed(key); !why.empty()) {
            result_ = why;
            return false;
        }
        world_->touch(key);
    }
    // Its object's name with it, unless it has one of its own.
    const bool named = object->name == title_of(*object);
    platform->name = name;
    platform->station = station;
    if (named) object->name = title_of(*object);
    this->changed();
    if (!draft_) world_->commit(tr("Change a platform"));
    return true;
}

void PlatformTools::draw_ui() {
    if (!track_scene()) {
        ui::wrapped_hint(tr("The route has no track scene."));
        return;
    }
    const auto key = draft_ ? std::optional(draft_->key) : chosen();
    auto* object = key ? world_->find(*key) : nullptr;
    auto* body = object ? object->get<TrackPlatformBody>() : nullptr;
    if (body) ui::wrapped_text(object->name.c_str());
    else ui::wrapped_hint(tr("The next platform:"));
    (void)names_ui(body ? object : nullptr);
    PlatformFields settings = body ? static_cast<PlatformFields>(*body) : next;
    const Shown* here = nullptr;
    if (body)
        if (const auto it = shown().find(key->id); it != shown_.end()) here = &it->second;
    const bool changed = settings_ui(settings, here);
    if (changed) {
        // The next platform like this one; on the side the mouse says, an
        // island where there is a track.
        const bool island = next.island;
        next = settings;
        if (body) next.island = island;
    }
    if (changed && body) {
        if (!draft_) (void)hold(*key, Draft::What::set, tr("Change a platform"));
        if (draft_ && draft_->key == *key) {
            *body = settings;
            this->changed();
            draft_->stale = true;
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
        if (here && here->line) ui::wrapped_text(trf("Length: %.0f m", here->line->length()).c_str());
        if (ImGui::Button(tr("Done (Enter)##platform"))) (void)finish();
        const char* back = tr("Drop (Esc)##platform");
        ui::same_line_for(back);
        if (ImGui::Button(back)) drop();
        return;
    }
    if (body && key) {
        const auto* span = object->get<TrackPlatform>();
        if (!here || !here->line) ui::wrapped_text(tr("It is on no track."));
        double length = span ? span->length : 0.0;
        row_label(tr("Its length, m"));
        ImGui::InputDouble("##platform_length", &length, 1.0, 25.0, "%.1f");
        if (span && ImGui::IsItemDeactivatedAfterEdit() && length >= shortest && length != span->length && !world_->stepping() && world_->why_fixed(*key).empty()) {
            world_->touch(*key);
            object->get<TrackPlatform>()->length = (std::min)(length, 5000.0);
            this->changed();
            world_->commit(tr("Change a platform"));
        }
        if (ui::wrapped_button(tr("To the other side of the track##platform")))
            result_ = change(*key, [](PlatformFields& p) { p.side = other(p.side); }, tr("Change a platform"));
        const auto it = shown().find(key->id);
        if (it != shown_.end() && wants_second(it->second) && ui::wrapped_button(tr("A platform for the other track too"))) {
            result_.clear();
            (void)add_second(*key, result_);
        }
    } else {
        ui::wrapped_hint(tr("Click the track where it begins, then where it ends."));
    }
    if (!result_.empty()) ui::wrapped_text(result_.c_str());
}

json5::Value PlatformTools::settings_json() const {
    auto value = platform_settings_value(next);
    mcp::set_member(value, "name", mcp::string_value(next_name));
    mcp::set_member(value, "station", mcp::string_value(next_station));
    mcp::set_member(value, "more", mcp::boolean_value(more));
    return value;
}

void PlatformTools::load_settings(const json5::Value& value) {
    if (!value.is_object()) return;
    next = platform_settings_from(value, next);
    next_name = string_of(value.find("name"), next_name);
    next_station = string_of(value.find("station"), next_station);
    more = bool_of(value.find("more"), more);
}

// ---- MCP ----------------------------------------------------------------------------

json5::Value PlatformTools::describe(const ObjectKey& key) {
    const auto* object = world_->find(key);
    const auto* span = object ? object->get<TrackPlatform>() : nullptr;
    const auto* body = object ? object->get<TrackPlatformBody>() : nullptr;
    if (!span) return mcp::null_value();
    auto out = mcp::object_value({{"id", mcp::number_value(static_cast<double>(key.id))},
                                  {"object", mcp::string_value(object->name)},
                                  {"name", mcp::string_value(span->name)},
                                  {"station", mcp::string_value(span->station)},
                                  {"length", mcp::number_value(rounded(span->length, 0.01))},
                                  {"built", mcp::boolean_value(body != nullptr)}});
    if (!body) return out;
    mcp::set_member(out, "side", mcp::string_value(word_of(side_words, body->side)));
    mcp::set_member(out, "settings", platform_settings_value(*body));
    const auto it = shown().find(key.id);
    const auto* line = it != shown_.end() ? it->second.line.get() : nullptr;
    mcp::set_member(out, "on_track", mcp::boolean_value(line != nullptr));
    if (!line) return out;
    // Its edge: from end to end, 25 m apart at most.
    std::vector<json5::Value> edge, things;
    const int parts = (std::max)(1, static_cast<int>(std::ceil(line->length() / 25.0)));
    for (int i = 0; i <= parts; ++i) {
        const double s = line->length() * i / parts;
        const auto at = line->at(s);
        const auto axis = line->track(s);
        auto value = place_value(at.edge);
        mcp::set_member(value, "along", mcp::number_value(rounded(s, 0.01)));
        mcp::set_member(value, "width", mcp::number_value(rounded(at.width, 0.001)));
        // (In the plane of the rails, as the clearance is.)
        const auto rails = track::over_track(axis, 0.0, 0.0);
        const double aside = glm::dot(at.edge - rails, track::over_track(axis, 1.0, 0.0) - rails);
        mcp::set_member(value, "from_axis", mcp::number_value(rounded(std::abs(aside), 0.001)));
        edge.push_back(std::move(value));
    }
    mcp::set_member(out, "edge", mcp::array_value(std::move(edge)));
    std::map<std::string, int> placed;
    for (const auto& thing : track::platform_things(*body, *line)) ++placed[body->things[thing.thing].model.path];
    for (const auto& [model, count] : placed) things.push_back(mcp::object_value({{"model", mcp::string_value(model)}, {"placed", mcp::number_value(count)}}));
    mcp::set_member(out, "things_placed", mcp::array_value(std::move(things)));
    return out;
}

void PlatformTools::add_tools(mcp::Endpoint& endpoint) {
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
    const auto with_settings = [](std::vector<std::pair<std::string, json5::Value>> properties) {
        const auto& typed = mcp::typed_schema;
        for (auto& p : std::vector<std::pair<std::string, json5::Value>>{
                 {"height", typed("number", "Over the rail heads, m (0..1.4): 0.2, 0.55 and 1.1 are the usual ones. Railed from 0.5 unless railing says.")},
                 {"width", typed("number", "m (1.5..30).")},
                 {"surface", typed("string", "asphalt, paving or slabs.")},
                 {"island", typed("boolean", "As wide as there is to the track beside.")},
                 {"wall", typed("string", "Under the edge: wall or posts.")},
                 {"start", typed("string", "Its first end: ramp, stairs or wall.")},
                 {"end", typed("string", "Its last end: ramp, stairs or wall.")},
                 {"railing", typed("boolean", "At the back and round the ends.")},
                 {"warning", typed("boolean", "The yellow line and the tactile paving.")},
                 {"edge", typed("number", "m from the track's axis; 0: by the structure clearance (GOST 9238), more in a curve.")},
                 {"material", typed("string", "Its top's own material from Content/ (\"Materials/x.material.json5\"); \"\": the surface's.")},
                 {"material_size", typed("number", "Metres the material's picture covers.")},
                 {"things", typed("array", "Models along it, all of them anew: {model (as a scene's Model names it), step m, first m, back m from the edge (0: at the back), turn degrees}.")}})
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
    const auto told = [this](const ObjectKey& key) { return mcp::text_result(json5::write(describe(key), {.strict = true})); };

    endpoint.add_tool({
        .name = "platform_list",
        .title = "The platforms",
        .description = "The track scene's platforms (docs/editor.md, \"Platforms\"): each its id, name, station, length, whether it is built "
                       "(or only the activities' platform on the track), its settings, its edge's places along it with the width and the "
                       "distance from the track's axis there, how many models stand on it. With id: that one alone.",
        .input_schema = object_schema({{"id", typed_schema("integer", "One platform.")}}, {}),
        .call =
            [this, off](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off(true)) return reply(std::move(*refused));
                std::vector<json5::Value> out;
                const auto* id = args.find("id");
                for (const auto* object : track_scene()->ordered())
                    if (object->get<TrackPlatform>() && (!id || !id->is_number() || object->id() == static_cast<scene::ObjectId>(id->number)))
                        out.push_back(describe({SceneKey::track_scene(), object->id()}));
                if (id && out.empty()) return reply(mcp::text_result("no such platform", true));
                reply(mcp::text_result(json5::write(mcp::object_value({{"platforms", mcp::array_value(std::move(out))}}), {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "platform_place",
        .title = "Build a platform",
        .description = "A platform along the track from its place nearest `from` to that nearest `to`, on the side of it `to` lies on, one "
                       "step of the undo, the ground brought to it: one object on the track, a TrackPlatform (its name, station) and what is "
                       "built. Where the next track leaves less room than its width it is an island between the two. Settings left out: the "
                       "Fill window's. preview true: shown in the picture as being placed and left so till platform_finish.",
        .input_schema = object_schema(with_settings({{"from", typed_schema("object", "A route place {tile_x, tile_z, x, z} by the track: x metres east and z north of the tile's centre.")},
                                                     {"to", typed_schema("object", "The same, where it ends, on the platform's side of the track.")},
                                                     {"name", typed_schema("string", "The platform's name (\"1\").")},
                                                     {"station", typed_schema("string", "The station's.")},
                                                     {"preview", typed_schema("boolean", "Shown as being placed.")}}),
                                      {"from", "to"}),
        .changes = true,
        .call =
            [this, off, place_of, step, told](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                const auto from = place_of(args.find("from")), to = place_of(args.find("to"));
                if (!from || !to) return reply(mcp::text_result("from, to: each {tile_x, tile_z, x, z}, on the map", true));
                const auto settings = platform_settings_from(args, next);
                reply(step([&] {
                    const auto name = std::exchange(next_name, string_of(args.find("name"), next_name)), station = std::exchange(next_station, string_of(args.find("station"), next_station));
                    std::string error;
                    std::optional<ObjectKey> key;
                    if (bool_of(args.find("preview"), false)) {
                        if (!on_) error = "set_tool fill, fill_mode platform first: it is shown as being placed";
                        else {
                            const auto was = std::exchange(next, settings);
                            if (begin(*from)) {
                                move_to(*to, false);
                                lay_draft(true);
                                key = draft_->key;
                            } else {
                                error = "not begun: no track by `from`";
                            }
                            next = was;
                        }
                    } else {
                        key = place(*from, *to, settings, error);
                    }
                    next_name = name;
                    next_station = station;
                    return key ? told(*key) : mcp::text_result(error, true);
                }));
            },
    });

    endpoint.add_tool({
        .name = "platform_finish",
        .title = "End the platform being placed",
        .description = "The platform platform_place shows as a preview (or the person is placing): kept as it is shown, or dropped.",
        .input_schema = object_schema({{"keep", typed_schema("boolean", "false: dropped, the ground as it was.")}}, {"keep"}),
        .changes = true,
        .call =
            [this, step, told](const json5::Value& args, const mcp::Reply& reply) {
                if (!drawing()) return reply(mcp::text_result("no platform is being placed", true));
                if (!bool_of(args.find("keep"), false)) {
                    drop();
                    return reply(mcp::text_result("dropped"));
                }
                const auto key = draft_->key;
                reply(step([&] { return finish() ? told(key) : mcp::text_result("too short", true); }));
            },
    });

    endpoint.add_tool({
        .name = "platform_set",
        .title = "Change a platform",
        .description = "A platform's settings, name, station, length or side, one step of the undo each; the ground follows. A platform of "
                       "the track with nothing built (platform_list: built false) is built by it. first, last: its ends dragged to the "
                       "track's place nearest there. second true: an island's other track gets its own platform too.",
        .input_schema = object_schema(with_settings({{"id", typed_schema("integer", "The platform.")},
                                                     {"name", typed_schema("string", "Its name.")},
                                                     {"station", typed_schema("string", "The station's.")},
                                                     {"length", typed_schema("number", "m from its first end.")},
                                                     {"side", typed_schema("string", "right or left of the way it faces.")},
                                                     {"first", typed_schema("object", "Where it is to begin: {tile_x, tile_z, x, z}.")},
                                                     {"last", typed_schema("object", "Where it is to end.")},
                                                     {"second", typed_schema("boolean", "The other track's platform.")}}),
                                      {"id"}),
        .changes = true,
        .call =
            [this, off, place_of, step, told](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(number_of(args.find("id"), 0))};
                const auto* object = world_->find(key);
                if (!object || !object->get<TrackPlatform>()) return reply(mcp::text_result("no such platform", true));
                reply(step([&]() -> mcp::ToolResult {
                    if (!track::is_platform_body(*object))
                        if (const auto error = make(key); !error.empty()) return mcp::text_result(error, true);
                    const auto& span = *object->get<TrackPlatform>();
                    const auto name = string_of(args.find("name"), span.name), station = string_of(args.find("station"), span.station);
                    const double length = std::clamp(number_of(args.find("length"), span.length), shortest, 5000.0);
                    if (name != span.name || station != span.station || length != span.length) {
                        if (const auto why = world_->why_fixed(key); !why.empty()) return mcp::text_result(why, true);
                        world_->touch(key);
                        auto* changing = world_->find(key);
                        const bool named = changing->name == title_of(*changing);
                        auto& now = *changing->get<TrackPlatform>();
                        now.name = name;
                        now.station = station;
                        now.length = length;
                        if (named) changing->name = title_of(*changing);
                        changed();
                        world_->commit(tr("Change a platform"));
                    }
                    const auto& body = *object->get<TrackPlatformBody>();
                    PlatformFields fields = platform_settings_from(args, body);
                    fields.side = of_word(side_words, string_of(args.find("side")), fields.side);
                    if (!(fields == body))
                        if (const auto error = change(key, [&](PlatformFields& p) { p = fields; }, tr("Change a platform")); !error.empty()) return mcp::text_result(error, true);
                    for (const bool last : {false, true})
                        if (const auto to = place_of(args.find(last ? "last" : "first"))) {
                            if (!grab_end(key, last)) return mcp::text_result("its end is not to be moved: it is on no track, or fixed", true);
                            move_to(*to, false);
                            if (!finish()) return mcp::text_result("not moved", true);
                        }
                    if (bool_of(args.find("second"), false)) {
                        std::string error;
                        if (!add_second(key, error)) return mcp::text_result(error, true);
                    }
                    return told(key);
                }));
            },
    });
}

} // namespace openrts::editor
