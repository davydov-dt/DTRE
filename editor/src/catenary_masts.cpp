// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The contact line's masts by hand (catenary_tools.hpp): one alone by the
// track, one put into a finished stretch and taken out of it, wires hung
// between those there are, a mast's own model and where the wires are fixed
// on it (kept in the model's import settings, beside it).

#include "catenary_tools.hpp"

#include "catenary_common.hpp"
#include "material_library.hpp"
#include "track_object_tools.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/json5_edit.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

namespace openrts::editor {

namespace json5 = core::json5;
namespace look = ui::look;
using ui::tr;
using ui::trf;
using namespace catenary_common;
using track::CatenaryMast;
using track::CatenarySupport;
using track::TrackSpot;

namespace {

constexpr double longest_hung = 100.0; // m of wire between two masts
// Told of a model for the first time: where openRTS's bracket has them on
// the straight, a mast 3.3 m from the axis.
constexpr CatenaryTools::Points default_points{{3.5, 8.05}, {3.2, 6.25}};
constexpr float dot_pixels = 8.0f;     // this near a model's point takes it

[[nodiscard]] int sign_of(const track::TrackSide side) { return side == track::TrackSide::left ? -1 : 1; }
[[nodiscard]] double rounded(const double v) { return std::round(v * 100.0) / 100.0; } // to the centimetre

// Each mast's way out from the track (none: rails gone under one).
[[nodiscard]] std::optional<std::vector<glm::dvec3>> sides_of(const track::CatenaryPosts& posts, const std::size_t count) {
    if (posts.posts.size() != count) return std::nullopt;
    std::vector<glm::dvec3> out;
    for (const auto& post : posts.posts) out.push_back(right_of(post.pose.heading) * static_cast<double>(post.side));
    return out;
}

// The side of the track a point is on (+1 right of its path's way).
[[nodiscard]] int side_by(const track::TrackPlaceFound& place, const glm::dvec3& point) {
    return glm::dot(point - place.pose.position, right_of(place.pose.heading)) < 0.0 ? -1 : 1;
}

void draw_segment_to(ImDrawList* list, const Picture& picture, const glm::dvec3& from, const ImVec2 to) {
    if (const auto at = picture.at(from)) list->AddLine(*at, to, colour_new, 1.8f);
}

[[nodiscard]] std::string apart_text(const double metres) {
    return metres < least_apart ? std::string(tr("They stand side by side: too near for wires.")) : trf("%.0f m between them: %.0f m at most.", metres, longest_hung);
}

} // namespace

bool catenary_by_hand(const track::TrackCatenary& line) {
    return !line.supports.empty() && std::all_of(line.supports.begin(), line.supports.end(), [](const auto& support) { return support.held; });
}

std::string CatenaryTools::free_name(const bool mast) const {
    std::set<std::string> names;
    if (const auto* s = objects_.track_scene())
        for (const auto* object : s->ordered())
            if (track::is_catenary_object(*object)) names.insert(object->name);
    for (std::size_t n = 1;; ++n)
        if (const auto name = mast ? trf("Mast %zu", n) : trf("Contact line %zu", n); !names.contains(name)) return name;
}

std::optional<track::TrackPlaceFound> CatenaryTools::at_spot(const TrackSpot& at) const {
    const auto* s = objects_.track_scene();
    const auto* object = s ? s->find(at.track) : nullptr;
    const auto path = object ? track::track_path(*object, at.path, objects_.pieces()) : std::nullopt;
    if (!path || at.distance < -0.01 || at.distance > path->length + 0.01) return std::nullopt;
    return track::TrackPlaceFound{.track = at.track, .path = at.path, .distance = at.distance, .pose = path->pose(at.distance)};
}

// ---- One alone ----

CatenarySupport CatenaryTools::stand(const track::TrackPlaceFound& at, const int side, const double away, const scene::ObjectId but, track::CatenaryGround::Why* const why) {
    const double asked = std::clamp(away, track::catenary_away_least, track::catenary_away_most);
    const TrackSpot from{at.track, at.path, at.distance};
    // A path's end has no way on: the way back then.
    bool against = false;
    auto way = ways()->on_from(from, against, 10.0);
    if (way.empty() || way.length < 0.01) way = ways()->on_from(from, against = true, 10.0);
    track::CatenaryGround::Room room;
    if (!way.empty()) room = ground(but).room(way, 0.0, against ? -side : side, asked, true);
    if (why) *why = room.why;
    // Taken right there: as far off as a step beside.
    for (const double s : {1.5, 3.0})
        if (!room.stand && way.length > s) room.stand = ground(but).room(way, s, against ? -side : side, asked, true).stand;
    auto support = track::catenary_support(at, {side, rounded(room.stand ? room.stand->away : asked)});
    support.held = support.on_bracket = true;
    return support;
}

std::optional<ObjectKey> CatenaryTools::place_mast(const TrackSpot& at, const track::TrackSide side, const double away, const CatenarySettings& settings,
                                                   std::string& error) {
    auto* world = objects_.frame_.world;
    if (!world || !world->active() || !objects_.track_scene()) {
        error = tr("The live world is off: open the project whose built route the game shows.");
        return std::nullopt;
    }
    const auto place = at_spot(at);
    if (!place) {
        error = tr("No track there.");
        return std::nullopt;
    }
    const auto support = stand(*place, side == track::TrackSide::left ? -1 : 1, away, 0);
    const auto before = world->track_revision();
    const auto key = world->make_object(SceneKey::track_scene(), free_name(true));
    auto* object = key ? world->find(*key) : nullptr;
    if (!object) {
        error = tr("The track scene did not take a new object.");
        world->cancel();
        return std::nullopt;
    }
    auto& line = object->add<track::TrackCatenary>();
    put_catenary_settings(line, settings);
    take_points(line);
    line.supports = {support};
    track::follow_catenary(*object, objects_.pieces());
    world->changed(SceneKey::track_scene());
    world->commit(tr("Place a mast"));
    rails_stay(before);
    world->choose(std::span(&*key, 1));
    return key;
}

std::optional<CatenarySupport> CatenaryTools::moved_alone(const ObjectKey& key, const glm::dvec3& point, std::string& error) {
    const auto* line = line_of(key);
    const auto place = objects_.track_place(point, objects_.reach);
    if (!line || line->supports.size() != 1 || !place) {
        error = trf("No track within %.0f m.", objects_.reach);
        return std::nullopt;
    }
    const auto there = stand(*place, side_by(*place, point), line->supports.front().away, key.id);
    auto put = line->supports.front(); // its look with it
    put.track = there.track;
    put.path = there.path;
    put.distance = there.distance;
    put.place = there.place;
    put.side = there.side;
    put.away = there.away;
    put.held = true;
    return put;
}

std::optional<CatenarySupport> CatenaryTools::moved_end(const ObjectKey& key, const bool last, const track::TrackPlaceFound& to, std::string& error) {
    scene::Object* object = nullptr;
    const auto* line = line_of(key, &object);
    if (!line || line->supports.size() < 2) return std::nullopt;
    const auto& now = last ? line->supports.back() : line->supports.front();
    const auto& beside = last ? line->supports[line->supports.size() - 2] : line->supports[1];
    const auto& posts = shown(*object).posts.posts;
    const auto way = ways()->find(spot(beside), {to.track, to.path, to.distance}, 2000.0);
    if (!way || posts.size() != line->supports.size()) {
        error = tr("No way along the rails between them without a turn back.");
        return std::nullopt;
    }
    const auto line_way = forward_of((last ? posts[posts.size() - 2] : posts[1]).pose.heading) * (last ? 1.0 : -1.0);
    if (glm::dot(line_way, forward_of(way->pose(0.0).heading)) < 0.0) {
        error = tr("That is back along the line.");
        return std::nullopt;
    }
    if (way->length < least_apart || way->length > longest_hung) {
        error = apart_text(way->length);
        return std::nullopt;
    }
    const auto room = ground(key.id).room(*way, way->length, sign_of(now.side) * (last ? 1 : -1), now.away, true);
    const auto there = track::catenary_support(to, {});
    auto put = now;
    put.track = there.track;
    put.path = there.path;
    put.distance = there.distance;
    put.place = there.place;
    if (room.stand) put.away = rounded(room.stand->away);
    return put;
}

void CatenaryTools::mast_in_picture(const bool click, const glm::dvec3& cursor, const track::TrackPlaceFound& place, const std::function<void(const std::string&)>& say,
                                    const Picture& picture) {
    using Why = track::CatenaryGround::Why;
    auto* s = objects_.track_scene();
    auto* list = ImGui::GetWindowDrawList();
    const TrackSpot at{place.track, place.path, place.distance};
    const int side = side_by(place, cursor);
    const auto over = ImGui::GetIO().KeyCtrl ? std::nullopt : stretch_over(at);
    Why why = Why::free;
    const auto support = stand(place, side, next.away, over ? over->first.id : 0, &why);
    track::TrackCatenary made;
    put_catenary_settings(made, next);
    take_points(made);
    const auto* line = over ? line_of(over->first) : &made;
    std::vector<CatenarySupport> supports{support};
    std::string error;
    if (over)
        if (auto with = with_mast(over->first, over->second, support, error)) supports = std::move(*with);
    const auto form = track::catenary_form(*line);
    const auto posts = track::catenary_posts(*s, supports, objects_.pieces(), line).posts;
    const auto index = over ? over->second + 1 : 0;
    if (index >= posts.size()) return;
    if (over) draw_wires(list, picture, std::span(posts).subspan(index - 1, (std::min<std::size_t>)(3, posts.size() - index + 1)), form, colour_new);
    draw_bracket(list, picture, posts[index], form, colour_new);
    draw_pole(list, picture, pole_of(posts[index], form), why == Why::free ? colour_new : colour_bad, true);
    auto text = trf("%.2f m from the track's axis", support.away);
    if (why == Why::turnout) text += std::string("\n") + tr("By a turnout's blades.");
    if (why == Why::crossing) text += std::string("\n") + tr("On a level crossing.");
    if (why == Why::track) text += std::string("\n") + tr("Too near another track.");
    if (why == Why::taken) text += std::string("\n") + tr("Something stands there.");
    if (over) text += "\n" + trf("Into %s; Ctrl: a mast apart.", World::label(*objects_.frame_.world->find(over->first)).c_str());
    say(text + "\n" + tr("Click: a mast here."));
    if (!click) return;
    const auto on = side < 0 ? track::TrackSide::left : track::TrackSide::right;
    error.clear();
    if (over) error = insert_mast(over->first, over->second, at, on, next.away);
    else (void)place_mast(at, on, next.away, next, error);
    result_ = error;
}

// ---- Into a stretch and out of it ----

std::optional<std::pair<ObjectKey, std::size_t>> CatenaryTools::stretch_over(const TrackSpot& at) {
    const auto* s = objects_.track_scene();
    const auto place = at_spot(at);
    if (!s || !place) return std::nullopt;
    const auto& p = place->pose.position;
    const auto from = [&](const track::CatenaryPost& post) { return std::hypot(post.pose.position.x - p.x, post.pose.position.z - p.z); };
    for (const auto* object : s->ordered()) {
        const auto* line = object->get<track::TrackCatenary>();
        if (!line || line->supports.size() < 2 || !object->active_in_hierarchy()) continue;
        const auto& now = shown(*object).posts;
        for (std::size_t i = 0; i + 1 < now.posts.size(); ++i) {
            const auto &a = now.posts[i], &b = now.posts[i + 1];
            const double span = std::hypot(b.pose.position.x - a.pose.position.x, b.pose.position.z - a.pose.position.z);
            if (now.of[i] + 1 != now.of[i + 1] || from(a) + from(b) > span * 1.2 + 2.0) continue;
            const auto way = ways()->find(spot(line->supports[now.of[i]]), spot(line->supports[now.of[i + 1]]), 1000.0);
            const auto along = way ? way->at(at) : std::nullopt;
            if (along && *along >= least_apart && *along <= way->length - least_apart) return std::pair{ObjectKey{SceneKey::track_scene(), object->id()}, now.of[i]};
        }
    }
    return std::nullopt;
}

std::optional<std::vector<CatenarySupport>> CatenaryTools::with_mast(const ObjectKey& key, const std::size_t after, const CatenarySupport& support, std::string& error) {
    scene::Object* object = nullptr;
    const auto* line = line_of(key, &object);
    const auto place = at_spot(spot(support));
    if (!line || !place || after + 1 >= line->supports.size()) {
        error = tr("Not a contact line.");
        return std::nullopt;
    }
    auto sides = sides_of(shown(*object).posts, line->supports.size());
    if (!sides) {
        error = tr("There are no rails under one of its masts: put that right first.");
        return std::nullopt;
    }
    auto supports = line->supports;
    const auto to = static_cast<std::ptrdiff_t>(after + 1);
    supports.insert(supports.begin() + to, support);
    sides->insert(sides->begin() + to, right_of(place->pose.heading) * static_cast<double>(sign_of(support.side)));
    if (!track::keep_sides(object->scene(), supports, *sides, objects_.pieces())) {
        error = tr("No track there.");
        return std::nullopt;
    }
    return supports;
}

std::string CatenaryTools::insert_mast(const ObjectKey& key, const std::size_t after, const TrackSpot& at, const track::TrackSide side, const double away) {
    const auto place = at_spot(at);
    if (!place) return tr("No track there.");
    std::string error;
    auto supports = with_mast(key, after, stand(*place, sign_of(side), away, key.id), error);
    if (!supports) return error;
    error = edit(key, [&](scene::Object&, track::TrackCatenary& l) { l.supports = std::move(*supports); }, tr("Put a mast into a contact line"));
    if (error.empty()) {
        objects_.frame_.world->choose(std::span(&key, 1));
        mast_of_ = key;
        mast_ = after + 1;
    }
    return error;
}

std::string CatenaryTools::take_mast(const ObjectKey& key, const std::size_t mast, const bool keep, std::optional<ObjectKey>* const alone) {
    auto* world = objects_.frame_.world;
    scene::Object* object = nullptr;
    auto* line = line_of(key, &object);
    if (!line || mast >= line->supports.size()) return tr("Not a contact line.");
    if (const auto why = world->why_fixed(key); !why.empty()) return why;
    if (line->supports.size() == 1) {
        if (!keep) world->destroy(std::span(&key, 1));
        return {};
    }
    const auto sides = sides_of(shown(*object).posts, line->supports.size());
    auto supports = line->supports;
    auto taken = supports[mast];
    const auto taken_look = track::catenary_mast(*line, taken);
    supports.erase(supports.begin() + static_cast<std::ptrdiff_t>(mast));
    // An end taken: the next one ends the wires as it did.
    if (mast == 0) supports.front().on_bracket = taken.on_bracket;
    if (mast == supports.size()) supports.back().on_bracket = taken.on_bracket;
    if (supports.size() == 1) supports.front().held = supports.front().on_bracket = true;
    if (sides) {
        auto left = *sides;
        left.erase(left.begin() + static_cast<std::ptrdiff_t>(mast));
        (void)track::keep_sides(object->scene(), supports, left, objects_.pieces());
    }
    const auto before = world->track_revision();
    world->touch(key);
    const auto settings = catenary_settings(*line);
    line->supports = std::move(supports);
    track::follow_catenary(*object, objects_.pieces());
    std::optional<ObjectKey> made;
    if (keep) made = world->make_object(SceneKey::track_scene(), free_name(true));
    if (auto* other = made ? world->find(*made) : nullptr) {
        auto& one = other->add<track::TrackCatenary>();
        put_catenary_settings(one, settings);
        one.mast.path = taken_look.model;
        one.mast_turn = taken_look.turn;
        one.brackets = taken_look.brackets;
        one.messenger_at = taken_look.messenger_at;
        one.contact_at = taken_look.contact_at;
        track::set_catenary_mast(one, taken, taken_look);
        taken.held = taken.on_bracket = true;
        one.supports = {taken};
        if (sides) (void)track::keep_sides(other->scene(), one.supports, std::span(&(*sides)[mast], 1), objects_.pieces());
        track::follow_catenary(*other, objects_.pieces());
    }
    world->changed(key.scene);
    world->commit(keep ? tr("Take a mast out of a contact line") : tr("Delete a contact line's mast"));
    rails_stay(before);
    mast_.reset();
    if (alone) *alone = made;
    return {};
}

// ---- The wires hung ----

std::optional<std::vector<CatenarySupport>> CatenaryTools::hung(const ObjectKey& a, const std::size_t mast_a, const ObjectKey& b, const std::size_t mast_b,
                                                                std::string& error) {
    scene::Object *first = nullptr, *second = nullptr;
    const auto *from = line_of(a, &first), *to = line_of(b, &second);
    const auto no = [&](std::string why) -> std::optional<std::vector<CatenarySupport>> {
        error = std::move(why);
        return std::nullopt;
    };
    if (!from || !to || mast_a >= from->supports.size() || mast_b >= to->supports.size()) return no(tr("Not a contact line."));
    if (a == b) return no(tr("They are in one line already."));
    const auto end_of = [](const track::TrackCatenary& line, const std::size_t mast) { return mast == 0 || mast + 1 == line.supports.size(); };
    if (!end_of(*from, mast_a) || !end_of(*to, mast_b)) return no(tr("Wires hang on it on both sides already."));
    const auto &posts = shown(*first).posts, &others_posts = shown(*second).posts;
    auto sides = sides_of(posts, from->supports.size()), more = sides_of(others_posts, to->supports.size());
    if (!sides || !more) return no(tr("There are no rails under one of its masts: put that right first."));
    auto supports = from->supports, others = to->supports;
    for (auto& support : others) track::set_catenary_mast(*from, support, track::catenary_mast(*to, support));
    // The first's mast last, the second's first.
    const bool turned = supports.size() > 1 && mast_a == 0, others_turned = others.size() > 1 && mast_b != 0;
    if (turned) {
        std::reverse(supports.begin(), supports.end());
        std::reverse(sides->begin(), sides->end());
    }
    if (others_turned) {
        std::reverse(others.begin(), others.end());
        std::reverse(more->begin(), more->end());
    }
    const auto way = ways()->find(spot(supports.back()), spot(others.front()), 2000.0);
    if (!way) return no(tr("No way along the rails between them without a turn back."));
    if (way->length < least_apart || way->length > longest_hung) return no(apart_text(way->length));
    // On from the line's end, not back along it.
    const auto back = [&](const double s, const track::CatenaryPost& post, const bool reversed) {
        return glm::dot(forward_of(way->pose(s).heading), forward_of(post.pose.heading)) * (reversed ? -1.0 : 1.0) < 0.0;
    };
    if ((supports.size() > 1 && back(0.0, posts.posts[mast_a], turned)) || (others.size() > 1 && back(way->length, others_posts.posts[mast_b], others_turned)))
        return no(tr("That is back along the line: hang them from its other end."));
    supports.back().held = others.front().held = true;
    supports.insert(supports.end(), others.begin(), others.end());
    sides->insert(sides->end(), more->begin(), more->end());
    if (!track::keep_sides(first->scene(), supports, *sides, objects_.pieces())) return no(tr("There are no rails under one of its masts: put that right first."));
    return supports;
}

std::optional<ObjectKey> CatenaryTools::hang(const ObjectKey& a, const std::size_t mast_a, const ObjectKey& b, const std::size_t mast_b, std::string& error) {
    auto* world = objects_.frame_.world;
    scene::Object *object = nullptr, *other = nullptr;
    auto *line = line_of(a, &object), *joined = line_of(b, &other);
    // The longer one goes on, its settings and its name with it.
    if (line && joined && a != b && joined->supports.size() > line->supports.size()) return hang(b, mast_b, a, mast_a, error);
    auto supports = hung(a, mast_a, b, mast_b, error);
    if (!supports) return std::nullopt;
    for (const auto& key : {a, b})
        if (error = world->why_fixed(key); !error.empty()) return std::nullopt;
    const bool turned = line->supports.size() > 1 && mast_a == 0;
    auto name = line->supports.size() > 1 ? object->name : free_name(false);
    const auto before = world->track_revision();
    world->touch(a);
    line->supports = std::move(*supports);
    if (turned && line->side != track::CatenarySide::automatic)
        line->side = line->side == track::CatenarySide::left ? track::CatenarySide::right : track::CatenarySide::left;
    object->name = std::move(name);
    track::follow_catenary(*object, objects_.pieces());
    world->changed(a.scene);
    world->drop(b);
    world->commit(tr("Hang the wires"));
    rails_stay(before);
    world->choose(std::span(&a, 1));
    mast_.reset();
    mast_of_ = a;
    return a;
}

std::optional<std::pair<ObjectKey, std::size_t>> CatenaryTools::mast_at(const TrackSpot& at) {
    if (const auto* s = objects_.track_scene())
        for (const auto* object : s->ordered())
            if (const auto* line = object->get<track::TrackCatenary>())
                for (std::size_t i = 0; i < line->supports.size(); ++i)
                    if (spot(line->supports[i]) == at) return std::pair{ObjectKey{SceneKey::track_scene(), object->id()}, i};
    return std::nullopt;
}

void CatenaryTools::hang_in_picture(const bool click, const std::optional<std::pair<ObjectKey, std::size_t>>& under, const std::function<void(const std::string&)>& say,
                                    const Picture& picture) {
    auto* s = objects_.track_scene();
    auto* list = ImGui::GetWindowDrawList();
    const auto from = chain_.empty() ? std::nullopt : mast_at(chain_.back());
    if (!chain_.empty() && !from) chain_.clear(); // gone meanwhile
    const auto post_of = [&](const std::pair<ObjectKey, std::size_t>& mast) -> std::optional<std::pair<track::CatenaryPost, track::CatenaryForm>> {
        const auto* object = s->find(mast.first.id);
        const auto& now = shown(*object);
        for (std::size_t i = 0; i < now.posts.posts.size(); ++i)
            if (now.posts.of[i] == mast.second) return std::pair{now.posts.posts[i], now.form};
        return std::nullopt;
    };
    const auto start = from ? post_of(*from) : std::nullopt;
    if (start) draw_pole(list, picture, pole_of(start->first, start->second), colour_new, true);
    if (!under) {
        if (start) draw_segment_to(list, picture, track::messenger_place(start->first, start->second), ImGui::GetIO().MousePos);
        say(start ? tr("Click the next mast. Esc: done.") : tr("Click a mast: the wires start there."));
        return;
    }
    const auto target = post_of(*under);
    if (!target) return;
    const auto* line = line_of(under->first);
    const auto place = spot(line->supports[under->second]);
    if (!from) {
        const bool end = under->second == 0 || under->second + 1 == line->supports.size();
        draw_pole(list, picture, pole_of(target->first, target->second), end ? colour_new : colour_bad, true);
        say(end ? tr("Click: the wires start here.") : tr("Wires hang on it on both sides already."));
        if (click && end) chain_ = {place};
        return;
    }
    if (*from == *under) {
        say(tr("Click the next mast. Esc: done."));
        return;
    }
    std::string error;
    const auto supports = hung(from->first, from->second, under->first, under->second, error);
    draw_pole(list, picture, pole_of(target->first, target->second), supports ? colour_new : colour_bad, true);
    if (!supports) {
        say(error);
        return;
    }
    const auto* first = line_of(from->first);
    const auto posts = track::catenary_posts(*s, *supports, objects_.pieces(), first).posts;
    const auto index = first->supports.size() - 1;
    if (index + 1 >= posts.size()) return;
    draw_wires(list, picture, std::span(posts).subspan(index, 2), track::catenary_form(*first), colour_new);
    const double span = glm::length(posts[index + 1].pose.position - posts[index].pose.position);
    const double most = (std::min)(track::catenary_span_for(posts[index].pose.curvature), track::catenary_span_for(posts[index + 1].pose.curvature));
    auto text = trf("Span %.0f m", span);
    if (span > most * 1.05 + 0.5) text += "\n" + trf("%.0f m at most there", most);
    say(text + "\n" + tr("Click: hang the wires."));
    if (!click) return;
    if (hang(from->first, from->second, under->first, under->second, error)) chain_.push_back(place);
    result_ = error;
}

std::string CatenaryTools::set_on_bracket(const ObjectKey& key, const std::size_t mast, const bool on_bracket) {
    const auto* line = line_of(key);
    if (!line || mast >= line->supports.size()) return tr("Not a contact line.");
    if (line->supports[mast].on_bracket == on_bracket) return {};
    return edit(
        key,
        [&](scene::Object&, track::TrackCatenary& l) {
            l.supports[mast].on_bracket = on_bracket;
            l.supports[mast].held = true;
        },
        tr("How a contact line ends"));
}

// ---- A mast's model and its points ----

std::string CatenaryTools::set_mast_look(const ObjectKey& key, const std::size_t mast, const CatenaryMast& mast_look) {
    const auto* line = line_of(key);
    if (!line || mast >= line->supports.size()) return tr("Not a contact line.");
    const auto wanted = mast_look.model.empty() ? track::catenary_mast(*line) : mast_look;
    if (track::catenary_mast(*line, line->supports[mast]) == wanted) return {};
    return edit(
        key,
        [&](scene::Object&, track::TrackCatenary& l) {
            auto& support = l.supports[mast];
            track::set_catenary_mast(l, support, wanted);
            // Laid again, a stretch keeps those put by hand alone.
            if (support.own) support.held = true;
        },
        tr("Change a mast's model"));
}

std::string CatenaryTools::model_source(const std::string& model) const {
    const auto* project = objects_.frame_.project;
    if (!project || model.empty()) return {};
    auto name = model;
    std::replace(name.begin(), name.end(), '\\', '/');
    if (const auto own = "ROUTES/" + project->id + "/"; core::fold_case(name).starts_with(core::fold_case(own))) name.erase(0, own.size());
    std::error_code ec;
    for (const auto& source : {name, "SHAPES/" + name})
        if (const auto file = content_path(project->content(), source); !file.empty() && std::filesystem::is_regular_file(file, ec)) return source;
    return {};
}

std::optional<CatenaryTools::Points> CatenaryTools::points_of(const std::string& model) const {
    if (model.empty()) return std::nullopt;
    // Asked every frame: the file is read again after half a second.
    const auto now = std::chrono::steady_clock::now();
    if (points_model_ == model && now - points_read_ < std::chrono::milliseconds(500)) return points_known_;
    points_model_ = model;
    points_read_ = now;
    points_known_.reset();
    const auto source = model_source(model);
    if (source.empty()) return std::nullopt;
    const auto text = read_text(content_path(objects_.frame_.project->content(), source + ".import.json5"));
    std::string error;
    const auto settings = text ? project::parse_import_settings(*text, error) : std::nullopt;
    if (settings && settings->mast_contact[1] > 0.0)
        points_known_ = Points{{settings->mast_messenger[0], settings->mast_messenger[1]}, {settings->mast_contact[0], settings->mast_contact[1]}};
    return points_known_;
}

void CatenaryTools::take_points(track::TrackCatenary& line) const {
    const auto points = points_of(line.mast.path).value_or(Points{});
    line.messenger_at = points.messenger;
    line.contact_at = points.contact;
}

std::string CatenaryTools::set_points(const std::string& model, std::optional<Points> points) {
    auto* world = objects_.frame_.world;
    auto* s = objects_.track_scene();
    const auto source = model_source(model);
    if (source.empty()) return tr("The model is not in the project: there is nowhere to keep its points.");
    const auto file = content_path(objects_.frame_.project->content(), source + ".import.json5");
    if (points)
        for (auto* p : {&points->messenger, &points->contact})
            *p = {rounded(std::clamp(p->x, 0.0, 8.0)), rounded(std::clamp(p->y, 3.0, 14.0))};
    FileChange change{.file = file, .before = read_text(file)};
    const auto value = points ? project::import_mast_text({points->messenger.x, points->messenger.y}, {points->contact.x, points->contact.y}) : std::string();
    if (change.before) change.after = value.empty() ? json5::remove_member(*change.before, {}, "mast") : json5::set_member(*change.before, {}, "mast", value);
    if (!change.after && points) {
        std::string why;
        auto settings = change.before ? project::parse_import_settings(*change.before, why).value_or(project::ImportSettings{}) : project::ImportSettings{};
        settings.mast_messenger = {points->messenger.x, points->messenger.y};
        settings.mast_contact = {points->contact.x, points->contact.y};
        change.after = project::import_settings_text(settings);
    }
    if (change.after == change.before) return {};
    std::string error;
    if (!apply_changes({change}, false, error)) return error;
    points_model_.clear();
    if (!world || !world->active() || !s) return {};
    // The lines with that model keep a copy, for the game.
    const auto wanted = core::fold_case(source);
    const auto with = points.value_or(Points{});
    const auto same = [&](const std::string& path) { return !path.empty() && core::fold_case(model_source(path)) == wanted; };
    const auto before = world->track_revision();
    for (auto* object : s->ordered()) {
        auto* line = object->get<track::TrackCatenary>();
        if (!line) continue;
        const bool whole = same(line->mast.path);
        const bool some = std::any_of(line->supports.begin(), line->supports.end(), [&](const auto& support) { return support.own && same(support.mast.path); });
        if (!whole && !some) continue;
        const ObjectKey key{SceneKey::track_scene(), object->id()};
        world->touch(key);
        if (whole) {
            line->messenger_at = with.messenger;
            line->contact_at = with.contact;
        }
        for (auto& support : line->supports)
            if (support.own && same(support.mast.path)) {
                support.messenger_at = with.messenger;
                support.contact_at = with.contact;
            }
        world->changed(key.scene);
    }
    const auto way = [this, change](const bool back) {
        std::string why;
        if (!apply_changes({change}, back, why)) result_ = why;
        points_model_.clear();
    };
    world->add_to_step([way] { way(true); }, [way] { way(false); }, 256);
    world->commit(tr("Where the wires are fixed on a mast"));
    rails_stay(before);
    return {};
}

bool CatenaryTools::points_ui(const std::string& model) {
    if (model.empty()) return false;
    ImGui::PushID("points");
    struct Pop {
        ~Pop() { ImGui::PopID(); }
    } pop;
    const auto now = points_of(model);
    if (!now && model_source(model).empty()) return false;
    bool told = now.has_value();
    if (look::checkbox(tr("The wires' points on the model"), &told)) {
        result_ = set_points(model, told ? std::optional(default_points) : std::nullopt);
        return true;
    }
    if (!now) return false;
    auto points = *now;
    bool given = false;
    look::begin_form("##points_form", label_share);
    given = number_row(tr("The messenger from the mast, m"), "##mx", points.messenger.x, 0.05, 0.25, "%.2f") || given;
    given = number_row(tr("The messenger over the rails, m"), "##my", points.messenger.y, 0.05, 0.25, "%.2f") || given;
    given = number_row(tr("The contact wire from the mast, m"), "##cx", points.contact.x, 0.05, 0.25, "%.2f") || given;
    given = number_row(tr("The contact wire over the rails, m"), "##cy", points.contact.y, 0.05, 0.25, "%.2f") || given;
    look::end_form();
    if (given) result_ = set_points(model, points);
    return given;
}

bool CatenaryTools::points_in_picture(const bool hovered, const std::optional<ObjectKey>& key, const std::function<void(const std::string&)>& say, const Picture& picture) {
    const auto* line = key ? line_of(*key) : nullptr;
    if (!line || !mast_ || *mast_ >= line->supports.size()) {
        point_grab_.reset();
        return false;
    }
    const auto& now = shown(*objects_.track_scene()->find(key->id));
    const auto at = std::find(now.posts.of.begin(), now.posts.of.end(), *mast_);
    if (at == now.posts.of.end()) return false;
    const auto& post = now.posts.posts[static_cast<std::size_t>(at - now.posts.of.begin())];
    const auto mast = track::catenary_mast(*line, line->supports[*mast_]);
    if (!mast.model.empty() && !mast.points()) return false; // not told yet
    const bool movable = !mast.model.empty() && !model_source(mast.model).empty();
    if (point_grab_ && point_grab_->model != mast.model) point_grab_.reset();
    const auto& mouse = ImGui::GetIO().MousePos;
    Points points{mast.messenger_at, mast.contact_at};
    if (point_grab_) {
        // The mouse's ray to the mast's plane across the track.
        const auto back = glm::inverse(picture.clip);
        const glm::vec2 on{(mouse.x - picture.pos.x) / picture.size.x * 2.0f - 1.0f, 1.0f - (mouse.y - picture.pos.y) / picture.size.y * 2.0f};
        const auto a = back * glm::vec4(on, 0.0f, 1.0f), b = back * glm::vec4(on, 0.5f, 1.0f);
        const auto from = picture.origin + glm::dvec3(a) / static_cast<double>(a.w), to = picture.origin + glm::dvec3(b) / static_cast<double>(b.w);
        const auto ray = glm::normalize(to - from), across = forward_of(post.pose.heading);
        const double facing = glm::dot(ray, across);
        if (std::abs(facing) > 0.05) {
            const auto p = track::on_mast(post, now.form, from + ray * (glm::dot(track::mast_place(post, now.form) - from, across) / facing));
            (point_grab_->contact ? point_grab_->now.contact : point_grab_->now.messenger) = {rounded(std::clamp(p.x, 0.0, 8.0)), rounded(std::clamp(p.y, 3.0, 14.0))};
        }
        points = point_grab_->now;
    }
    const std::array places{mast.model.empty() ? track::messenger_place(post, now.form) : track::from_mast(post, now.form, points.messenger),
                            mast.model.empty() ? track::contact_place(post, now.form) : track::from_mast(post, now.form, points.contact)};
    auto* list = ImGui::GetWindowDrawList();
    std::optional<bool> held;
    if (point_grab_) held = point_grab_->contact;
    float nearest = dot_pixels;
    for (const bool contact : {false, true}) {
        const auto dot = picture.at(places[contact ? 1 : 0]);
        if (!dot) continue;
        if (const float pixels = pixels_between(*dot, mouse); hovered && !point_grab_ && pixels < nearest) {
            nearest = pixels;
            held = contact;
        }
        list->AddCircleFilled(*dot, 5.0f, colour_edge);
        list->AddCircleFilled(*dot, 4.0f, movable ? colour_new : colour_chosen);
    }
    if (!held) return false;
    if (const auto dot = picture.at(places[*held ? 1 : 0])) list->AddCircle(*dot, 7.0f, colour_white, 0, 2.0f);
    const auto p = track::on_mast(post, now.form, places[*held ? 1 : 0]);
    say((*held ? trf("The contact wire: %.2f m from the mast, %.2f m over the rails", p.x, p.y) : trf("The messenger: %.2f m from the mast, %.2f m over the rails", p.x, p.y))
        + (movable && !point_grab_ ? "\n" + std::string(tr("Drag it to its place on the model.")) : std::string()));
    if (point_grab_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const auto grab = *std::exchange(point_grab_, std::nullopt);
        result_ = set_points(grab.model, grab.now);
    } else if (!point_grab_ && movable && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        point_grab_ = PointGrab{.model = mast.model, .now = points, .contact = *held};
    }
    return movable;
}

bool CatenaryTools::delete_mast() {
    if (objects_.frame_.tool != Tool::track_objects || objects_.placing != TrackPlacing::catenary || !mast_) return false;
    const auto key = chosen();
    const auto* line = key ? line_of(*key) : nullptr;
    if (!line || line->supports.size() < 2 || *mast_ >= line->supports.size() || objects_.frame_.world->choice().size() != 1) return false;
    result_ = take_mast(*key, *mast_, false);
    return true;
}

// ---- MCP ----

void CatenaryTools::add_mast_tools(mcp::Endpoint& endpoint, const MastToolParts& parts) {
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto result = [](json5::Value value) { return mcp::text_result(json5::write(value, {.strict = true})); };
    {
        auto properties = parts.settings;
        properties.insert(properties.begin(), {{"place", parts.place},
                                               {"on", mcp::enum_schema({"nearest", "right", "left"}, "The side of the track object's own way (nearest: the one the place is on).")},
                                               {"alone", typed_schema("boolean", "Not into the stretch whose wires pass there (default false: into it).")},
                                               {"reach", parts.reach}});
        endpoint.add_tool({
            .name = "contact_mast_place",
            .title = "Place a contact line's mast",
            .description = "One mast by the track nearest `place` (one step of the undo): alone with its bracket, no wires till contact_line_hang; or, where a finished "
                           "stretch's wires pass over that place, into that stretch. mast, mast_turn, brackets, height, away, drop, current, wires as contact_line_draw's. "
                           "Answers the line it is (contact_lines: one mast) or is in.",
            .input_schema = object_schema(std::move(properties), {"place"}),
            .changes = true,
            .call =
                [this, parts, result](const json5::Value& args, const mcp::Reply& reply) {
                    if (auto o = parts.off()) return reply(*o);
                    std::string error;
                    const auto point = parts.point(args.find("place"), error);
                    const auto at = point ? parts.spot(args.find("place"), std::clamp(number_of(args.find("reach"), 25.0), 0.1, 1000.0), error) : std::nullopt;
                    const auto place = at ? at_spot(*at) : std::nullopt;
                    if (!place) return reply(mcp::text_result(error.empty() ? "no track there" : error, true));
                    const auto on = string_of(args.find("on"));
                    const auto d = *point - place->pose.position;
                    const bool left = on == "left" || (on != "right" && glm::dot(d, right_of(place->pose.heading)) < 0.0);
                    const auto side = left ? track::TrackSide::left : track::TrackSide::right;
                    const auto settings = parts.read(args);
                    if (const auto over = bool_of(args.find("alone"), false) ? std::nullopt : stretch_over(*at)) {
                        if (error = insert_mast(over->first, over->second, *at, side, settings.away); !error.empty()) return reply(mcp::text_result(error, true));
                        return reply(result(describe(over->first, true)));
                    }
                    const auto key = place_mast(*at, side, settings.away, settings, error);
                    if (!key) return reply(mcp::text_result(error, true));
                    reply(result(describe(*key, true)));
                },
        });
    }
    endpoint.add_tool({
        .name = "contact_line_hang",
        .title = "Hang wires between masts",
        .description = "Wires hung from mast to mast in turn (one step of the undo for each span): masts [{id, mast}]: a line's id and its mast's number from 1 (left out: "
                       "1). Each stands alone or is its stretch's end; what they were in is one stretch after. Up to 100 m apart, along the rails. Answers the line.",
        .input_schema = object_schema({{"masts", typed_schema("array", "Two or more {id, mast}.")}}, {"masts"}),
        .changes = true,
        .call =
            [this, parts, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = parts.off()) return reply(*o);
                const auto* list = args.find("masts");
                if (!list || !list->is_array() || list->items.size() < 2) return reply(mcp::text_result("masts: two or more {id, mast}", true));
                // By their places: a line's masts get other numbers as it grows.
                std::vector<TrackSpot> spots;
                for (const auto& item : list->items) {
                    const auto* line = line_of({SceneKey::track_scene(), static_cast<scene::ObjectId>(number_of(item.find("id"), 0.0))});
                    const auto mast = static_cast<std::size_t>((std::max)(number_of(item.find("mast"), 1.0), 1.0)) - 1;
                    if (!line || mast >= line->supports.size()) return reply(mcp::text_result("no such mast", true));
                    spots.push_back(spot(line->supports[mast]));
                }
                std::optional<ObjectKey> line;
                for (std::size_t i = 0; i + 1 < spots.size(); ++i) {
                    const auto a = mast_at(spots[i]), b = mast_at(spots[i + 1]);
                    std::string error;
                    line = a && b ? hang(a->first, a->second, b->first, b->second, error) : std::nullopt;
                    if (!line) return reply(mcp::text_result("from the " + std::to_string(i + 1) + ". to the next: " + (error.empty() ? "gone" : error), true));
                }
                reply(result(describe(*line, true)));
            },
    });
    endpoint.add_tool({
        .name = "contact_mast_points",
        .title = "Where the wires are fixed on a mast's model",
        .description = "Of a model of the project: messenger, contact: [m from the mast's axis towards the track, m over the rail heads], kept beside the model (its "
                       ".import.json5) and taken by every contact line with it (one step of the undo); clear: they go. With neither, what they are now. Answers them.",
        .input_schema = object_schema({{"model", typed_schema("string", "The model's file in Content/.")},
                                       {"messenger", typed_schema("array", "[m, m]")},
                                       {"contact", typed_schema("array", "[m, m]")},
                                       {"clear", typed_schema("boolean", "None.")}},
                                      {"model"}),
        .changes = true,
        .call =
            [this, parts, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = parts.off()) return reply(*o);
                const auto model = string_of(args.find("model"));
                if (model_source(model).empty()) return reply(mcp::text_result("no such model in Content/: " + model, true));
                auto points = points_of(model);
                const auto read = [&](const char* name, glm::dvec2& to) {
                    const auto* at = args.find(name);
                    if (!at || !at->is_array() || at->items.size() != 2 || !at->items[0].is_number() || !at->items[1].is_number()) return false;
                    to = {at->items[0].number, at->items[1].number};
                    return true;
                };
                Points given = points.value_or(default_points);
                const bool one = read("messenger", given.messenger), other = read("contact", given.contact);
                const bool clear = bool_of(args.find("clear"), false);
                if (one || other || clear) {
                    if (const auto error = set_points(model, clear ? std::nullopt : std::optional(given)); !error.empty()) return reply(mcp::text_result(error, true));
                    points = points_of(model);
                }
                const auto pair = [](const glm::dvec2& p) { return mcp::array_value({mcp::number_value(p.x), mcp::number_value(p.y)}); };
                reply(result(points ? mcp::object_value({{"messenger", pair(points->messenger)}, {"contact", pair(points->contact)}}) : mcp::object_value({})));
            },
    });
}

} // namespace openrts::editor
