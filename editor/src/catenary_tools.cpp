// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "catenary_tools.hpp"

#include "catenary_common.hpp"
#include "track_object_common.hpp"
#include "track_object_tools.hpp"

#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <set>
#include <utility>

#include <glm/geometric.hpp>

namespace openrts::editor {

namespace json5 = core::json5;
namespace look = ui::look;
using ui::tr;
using ui::trf;
using namespace catenary_common;
using track::CatenaryCurrent;
using track::CatenaryLaid;
using track::CatenaryPost;
using track::CatenarySide;
using track::CatenarySupport;
using track::TrackSpot;

namespace {

std::vector<CatenarySupport> held_of(const track::TrackCatenary& line) {
    std::vector<CatenarySupport> held;
    for (const auto& support : line.supports)
        if (support.held) held.push_back(support);
    return held;
}

track::CatenaryForm form_of(const CatenarySettings& settings) {
    track::TrackCatenary line;
    put_catenary_settings(line, settings);
    return track::catenary_form(line);
}

CatenarySettings clamped(CatenarySettings s) {
    s.mast_turn = std::remainder(s.mast_turn, 360.0);
    if (s.span != 0.0) s.span = std::clamp(s.span, track::catenary_span_least, track::catenary_span_most);
    s.height = std::clamp(s.height, track::catenary_height_least, track::catenary_height_most);
    s.away = std::clamp(s.away, track::catenary_away_least, track::catenary_away_most);
    s.drop = std::clamp(s.drop, 0.8, 3.0);
    s.wires = (std::min)(s.wires, 2u);
    return s;
}

// The masts go elsewhere with these.
bool same_places(const CatenarySettings& a, const CatenarySettings& b) {
    return a.side == b.side && a.span == b.span && a.height == b.height && a.away == b.away;
}

constexpr std::array<std::pair<const char*, CatenarySide>, 3> sides{{{"automatic", CatenarySide::automatic}, {"right", CatenarySide::right}, {"left", CatenarySide::left}}};
constexpr std::array<std::pair<const char*, CatenaryCurrent>, 3> currents{
    {{"alternating", CatenaryCurrent::alternating}, {"direct", CatenaryCurrent::direct}, {"none", CatenaryCurrent::none}}};

template <typename T, std::size_t n>
const char* word_of(const std::array<std::pair<const char*, T>, n>& words, const T value) {
    for (const auto& [word, v] : words)
        if (v == value) return word;
    return words.front().first;
}
template <typename T, std::size_t n>
T of_word(const std::array<std::pair<const char*, T>, n>& words, const std::string& word, const T otherwise) {
    for (const auto& [w, v] : words)
        if (word == w) return v;
    return otherwise;
}

json5::Value settings_value(const CatenarySettings& s) {
    return mcp::object_value({{"mast", mcp::string_value(s.mast)},
                              {"mast_turn", mcp::number_value(s.mast_turn)},
                              {"brackets", mcp::boolean_value(s.brackets)},
                              {"side", mcp::string_value(word_of(sides, s.side))},
                              {"span", mcp::number_value(s.span)},
                              {"height", mcp::number_value(s.height)},
                              {"away", mcp::number_value(s.away)},
                              {"drop", mcp::number_value(s.drop)},
                              {"current", mcp::string_value(word_of(currents, s.current))},
                              {"wires", mcp::number_value(s.wires)}});
}

// Those given; the rest as they are.
CatenarySettings settings_from(const json5::Value& value, CatenarySettings s) {
    s.mast = string_of(value.find("mast"), s.mast);
    s.mast_turn = number_of(value.find("mast_turn"), s.mast_turn);
    s.brackets = bool_of(value.find("brackets"), s.brackets);
    s.side = of_word(sides, string_of(value.find("side")), s.side);
    s.span = number_of(value.find("span"), s.span);
    s.height = number_of(value.find("height"), s.height);
    s.away = number_of(value.find("away"), s.away);
    s.drop = number_of(value.find("drop"), s.drop);
    s.current = of_word(currents, string_of(value.find("current")), s.current);
    s.wires = static_cast<std::uint32_t>(std::clamp(number_of(value.find("wires"), s.wires), 0.0, 2.0));
    return clamped(s);
}

std::string laid_text(const CatenaryLaid& laid) { return trf("%zu masts, %s", laid.supports.size(), length_text(laid.length).c_str()); }

std::string fault_text(const track::CatenaryFault& fault) {
    const auto [message, arguments] = track::catenary_fault_text(fault);
    return filled(tr(message.c_str()), arguments);
}

// The place of a way nearest a route point, m along it.
std::optional<double> nearest_along(const track::TrackWay& way, const glm::dvec3& point) {
    std::optional<double> best;
    double aside = 1e9;
    for (const auto& leg : way.legs) {
        const auto found = track::nearest_on_path(leg.line, point);
        if (!found) continue;
        const double distance = std::clamp(found->distance, (std::min)(leg.from, leg.to), (std::max)(leg.from, leg.to));
        const auto at = leg.line.pose(distance).position;
        const double away = std::hypot(at.x - point.x, at.z - point.z);
        if (away >= aside) continue;
        aside = away;
        best = leg.start + std::abs(distance - leg.from);
    }
    return best;
}

} // namespace

void put_catenary_settings(track::TrackCatenary& line, const CatenarySettings& s) {
    line.mast.path = s.mast;
    line.mast_turn = s.mast_turn;
    line.brackets = s.brackets;
    line.side = s.side;
    line.span = s.span;
    line.height = s.height;
    line.away = s.away;
    line.drop = s.drop;
    line.current = s.current;
    line.wires = s.wires;
}

CatenarySettings catenary_settings(const track::TrackCatenary& line) {
    return {.mast = line.mast.path, .mast_turn = line.mast_turn, .brackets = line.brackets, .side = line.side, .span = line.span, .height = line.height,
            .away = line.away, .drop = line.drop, .current = line.current, .wires = line.wires};
}

std::string catenary_problem_text(const CatenaryLaid& laid) {
    switch (laid.problem) {
    case CatenaryLaid::Problem::none: return {};
    case CatenaryLaid::Problem::no_way: return tr("No way along the rails between them without a turn back.");
    case CatenaryLaid::Problem::too_short: return trf("Too short: %.0f m, %.0f m at least.", laid.length, track::catenary_least_length);
    case CatenaryLaid::Problem::no_room: return tr("Tracks on both sides: no room for masts. A gantry over the tracks is placed as a model for now.");
    }
    return {};
}

std::string catenary_notes_text(const CatenaryLaid& laid) {
    std::string out;
    const auto add = [&](const std::string& text) { out += (out.empty() ? "" : "\n") + text; };
    if (laid.no_room > 0.0) add(trf("No room between the tracks along %.0f m: a gantry is placed as a model for now.", laid.no_room));
    if (!laid.blocked.empty()) add(trf("Masts with nowhere to stand: %zu", laid.blocked.size()));
    if (!laid.too_long.empty()) add(trf("Spans longer than the curves let them be: %zu", laid.too_long.size()));
    return out;
}

// ---- The work ----

const std::shared_ptr<const track::TrackWays>& CatenaryTools::ways() {
    const auto revision = objects_.frame_.world ? objects_.frame_.world->track_revision() : 0;
    if (!ways_ || ways_revision_ != revision) {
        ways_ = std::make_shared<const track::TrackWays>(objects_.index());
        ways_revision_ = revision;
        ground_.reset();
    }
    return ways_;
}

const track::CatenaryGround& CatenaryTools::ground(const scene::ObjectId but) {
    const auto now = ways();
    if (!ground_ || ground_revision_ != ways_revision_ || ground_but_ != but) {
        ground_ = std::make_unique<track::CatenaryGround>(*objects_.track_scene(), objects_.pieces(), now, but);
        ground_revision_ = ways_revision_;
        ground_but_ = but;
    }
    return *ground_;
}

CatenaryLaid CatenaryTools::lay(const TrackSpot& from, const TrackSpot& to, const CatenarySettings& settings, const std::span<const CatenarySupport> held,
                                const scene::ObjectId but) {
    if (!objects_.track_scene()) return {.problem = CatenaryLaid::Problem::no_way};
    return track::lay_catenary(ground(but), {.from = from, .to = to, .side = settings.side, .span = settings.span, .height = settings.height,
                                             .away = settings.away, .held = {held.begin(), held.end()}});
}

const CatenaryTools::Shown& CatenaryTools::shown(const scene::Object& object) {
    auto& shown = shown_[object.id()];
    const auto revision = objects_.frame_.world->track_revision();
    if (shown.revision == revision && !shown.posts.posts.empty()) return shown;
    shown = {.revision = revision, .posts = track::catenary_posts(object, objects_.pieces()), .form = track::catenary_form(*object.get<track::TrackCatenary>())};
    const auto& posts = shown.posts.posts;
    for (std::size_t i = 1; i < posts.size(); ++i) shown.length += glm::length(posts[i].pose.position - posts[i - 1].pose.position);
    return shown;
}

std::vector<track::CatenaryFault> CatenaryTools::faults(const ObjectKey& key) {
    const auto* s = objects_.track_scene();
    const auto* object = s && key.scene.track ? s->find(key.id) : nullptr;
    if (!object || !object->get<track::TrackCatenary>()) return {};
    return track::catenary_faults(*object, objects_.pieces(), *ways());
}

const CatenaryTools::Preview& CatenaryTools::preview(const TrackSpot& from, const TrackSpot& to, const CatenarySettings& settings,
                                                     const std::span<const CatenarySupport> held, const scene::ObjectId but) {
    const auto revision = objects_.frame_.world->track_revision();
    const auto now = std::chrono::steady_clock::now();
    if (preview_) {
        const auto& p = *preview_;
        const bool same = p.revision == revision && p.settings == settings && p.but == but && std::equal(p.held.begin(), p.held.end(), held.begin(), held.end());
        if (same && p.from == from && p.to == to) return p;
        // A long stretch is not laid at every step of the mouse; at a click
        // or a drag's end it is.
        if (same && p.took_ms > 8.0 && !ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::IsMouseDown(ImGuiMouseButton_Left) == (but != 0)
            && std::chrono::duration<double, std::milli>(now - p.at).count() < p.took_ms * 4.0)
            return p;
    }
    Preview p{.from = from, .to = to, .settings = settings, .held = {held.begin(), held.end()}, .but = but, .revision = revision};
    p.laid = lay(from, to, settings, held, but);
    if (p.laid.ok()) {
        track::TrackCatenary line;
        put_catenary_settings(line, settings);
        take_points(line);
        p.posts = track::catenary_posts(*objects_.track_scene(), p.laid.supports, objects_.pieces(), &line).posts;
    }
    p.at = std::chrono::steady_clock::now();
    p.took_ms = std::chrono::duration<double, std::milli>(p.at - now).count();
    preview_ = std::move(p);
    return *preview_;
}

track::TrackCatenary* CatenaryTools::line_of(const ObjectKey& key, scene::Object** object) {
    auto* world = objects_.frame_.world;
    auto* found = world && key.scene.track ? world->find(key) : nullptr;
    if (object) *object = found;
    return found ? found->get<track::TrackCatenary>() : nullptr;
}

std::optional<ObjectKey> CatenaryTools::chosen() {
    auto* world = objects_.frame_.world;
    if (!world) return std::nullopt;
    const auto& choice = world->choice();
    for (auto it = choice.rbegin(); it != choice.rend(); ++it)
        if (it->scene.track && line_of(*it)) return *it;
    return std::nullopt;
}

void CatenaryTools::rails_stay(const std::uint64_t before) {
    const auto now = objects_.frame_.world->track_revision();
    track_.built().train_paths_changed(before, now);
    if (objects_.index_revision_ == before) objects_.index_revision_ = now;
    if (ways_ && ways_revision_ == before) ways_revision_ = now;
    ground_.reset(); // the masts
}

std::optional<ObjectKey> CatenaryTools::draw(const TrackSpot& from, const TrackSpot& to, const CatenarySettings& settings, std::string name, std::string& error) {
    auto* world = objects_.frame_.world;
    auto* s = objects_.track_scene();
    if (!world || !world->active() || !s) {
        error = tr("The live world is off: open the project whose built route the game shows.");
        return std::nullopt;
    }
    const auto asked = clamped(settings);
    auto laid = lay(from, to, asked);
    if (!laid.ok()) {
        error = catenary_problem_text(laid);
        return std::nullopt;
    }
    std::set<std::string> names;
    std::size_t drawn = 0;
    for (const auto* object : s->ordered())
        if (const auto* other = object->get<track::TrackCatenary>()) {
            names.insert(object->name);
            if (other->supports.size() != 1) ++drawn;
        }
    if (name.empty()) {
        const auto start = objects_.train_paths().name_near(laid.supports.front().place), end = objects_.train_paths().name_near(laid.supports.back().place);
        if (!start.empty() && !end.empty() && start != end) name = trf("Contact line %s", (start + " — " + end).c_str());
        if (names.contains(name)) name.clear();
    }
    for (std::size_t n = drawn + 1; name.empty(); ++n)
        if (const auto numbered = trf("Contact line %zu", n); !names.contains(numbered)) name = numbered;
    const auto before = world->track_revision();
    const auto key = world->make_object(SceneKey::track_scene(), name);
    auto* object = key ? world->find(*key) : nullptr;
    if (!object) {
        error = tr("The track scene did not take a new object.");
        world->cancel();
        return std::nullopt;
    }
    auto& line = object->add<track::TrackCatenary>();
    put_catenary_settings(line, asked);
    take_points(line);
    line.supports = std::move(laid.supports);
    track::follow_catenary(*object, objects_.pieces());
    world->changed(SceneKey::track_scene());
    world->commit(tr("Draw a contact line"));
    rails_stay(before);
    world->choose(std::span(&*key, 1));
    return key;
}

std::string CatenaryTools::edit(const ObjectKey& key, const std::function<void(scene::Object&, track::TrackCatenary&)>& change, const std::string& step) {
    auto* world = objects_.frame_.world;
    scene::Object* object = nullptr;
    auto* line = line_of(key, &object);
    if (!line) return tr("Not a contact line.");
    if (const auto why = world->why_fixed(key); !why.empty()) return why;
    const auto before = world->track_revision();
    world->touch(key);
    change(*object, *line);
    world->changed(key.scene);
    world->commit(step);
    rails_stay(before);
    return {};
}

std::string CatenaryTools::set_ends(const ObjectKey& key, const TrackSpot& from, const TrackSpot& to) {
    const auto* line = line_of(key);
    if (!line || line->supports.empty()) return tr("Not a contact line.");
    // An end put by hand moves alone: no mast is placed anew for it.
    const bool first = from != spot(line->supports.front()), last = to != spot(line->supports.back());
    if ((first && line->supports.front().held) || (last && line->supports.back().held)) {
        for (const bool end : {false, true}) {
            if (!(end ? last : first)) continue;
            if (!(end ? line_of(key)->supports.back() : line_of(key)->supports.front()).held) {
                const auto& now = line_of(key)->supports;
                if (const auto error = set_ends(key, end ? spot(now.front()) : from, end ? to : spot(now.back())); !error.empty()) return error;
                continue;
            }
            std::string error;
            const auto place = at_spot(end ? to : from);
            const auto put = place ? moved_end(key, end, *place, error) : std::nullopt;
            if (!put) return error.empty() ? std::string(tr("No track there.")) : error;
            if (error = edit(key, [&](scene::Object&, track::TrackCatenary& l) { (end ? l.supports.back() : l.supports.front()) = *put; }, tr("Move a contact line's end"));
                !error.empty())
                return error;
        }
        return {};
    }
    auto laid = lay(from, to, catenary_settings(*line), held_of(*line), key.id);
    if (!laid.ok()) return catenary_problem_text(laid);
    return edit(key, [&](scene::Object&, track::TrackCatenary& l) { l.supports = std::move(laid.supports); }, tr("Move a contact line's end"));
}

std::string CatenaryTools::set_settings(const ObjectKey& key, const CatenarySettings& settings) {
    const auto* line = line_of(key);
    if (!line) return tr("Not a contact line.");
    const auto asked = clamped(settings), was = catenary_settings(*line);
    if (asked == was) return {};
    auto supports = line->supports;
    if (!same_places(asked, was) && supports.size() > 1 && !catenary_by_hand(*line)) {
        auto laid = lay(spot(supports.front()), spot(supports.back()), asked, held_of(*line), key.id);
        if (!laid.ok()) return catenary_problem_text(laid);
        supports = std::move(laid.supports);
    }
    return edit(
        key,
        [&](scene::Object&, track::TrackCatenary& l) {
            put_catenary_settings(l, asked);
            if (asked.mast != was.mast) take_points(l);
            l.supports = std::move(supports);
        },
        tr("Change a contact line's settings"));
}

std::string CatenaryTools::set_name(const ObjectKey& key, const std::string& name) {
    return edit(key, [&](scene::Object& object, track::TrackCatenary&) { object.name = name; }, tr("Rename a contact line"));
}

std::string CatenaryTools::lay_again(const ObjectKey& key) {
    const auto* line = line_of(key);
    if (!line || line->supports.size() < 2) return tr("Not a contact line.");
    if (catenary_by_hand(*line)) return {};
    auto laid = lay(spot(line->supports.front()), spot(line->supports.back()), catenary_settings(*line), held_of(*line), key.id);
    if (!laid.ok()) return catenary_problem_text(laid);
    if (laid.supports == line->supports) return {};
    return edit(key, [&](scene::Object&, track::TrackCatenary& l) { l.supports = std::move(laid.supports); }, tr("Place a contact line's masts again"));
}

std::optional<CatenarySupport> CatenaryTools::moved(const ObjectKey& key, const std::size_t mast, const glm::dvec3& point, std::string& error) {
    const auto* line = line_of(key);
    if (!line || mast >= line->supports.size()) return std::nullopt;
    const auto& now = line->supports[mast];
    if (line->supports.size() == 1) return moved_alone(key, point, error);
    if (mast == 0 || mast + 1 == line->supports.size()) {
        const auto place = now.held ? objects_.track_place(point, objects_.reach) : std::nullopt;
        if (!place) error = now.held ? trf("No track within %.0f m.", objects_.reach) : std::string(tr("The line's end: the stretch is laid again with it."));
        return place ? moved_end(key, mast != 0, *place, error) : std::nullopt;
    }
    error = tr("No rails between its neighbours.");
    const auto way = ways()->find(spot(line->supports[mast - 1]), spot(line->supports[mast + 1]), 1000.0);
    if (!way || way->length < least_apart * 2.0) return std::nullopt;
    const auto along = nearest_along(*way, point);
    if (!along) return std::nullopt;
    const double s = std::clamp(*along, least_apart, way->length - least_apart);
    const int side = now.side == track::TrackSide::left ? -1 : 1;
    const auto room = ground(key.id).room(*way, s, side, line->away, true);
    const auto there = track::catenary_support(way->place(s), {side, room.stand ? room.stand->away : now.away});
    auto put = now; // its look with it
    put.track = there.track;
    put.path = there.path;
    put.distance = there.distance;
    put.place = there.place;
    put.away = std::round(there.away * 100.0) / 100.0;
    put.held = true;
    error.clear();
    return put;
}

std::string CatenaryTools::move_mast(const ObjectKey& key, const std::size_t mast, const glm::dvec3& point) {
    std::string error;
    const auto put = moved(key, mast, point, error);
    if (!put) return error.empty() ? std::string(tr("Not a contact line.")) : error;
    return edit(key, [&](scene::Object&, track::TrackCatenary& l) { l.supports[mast] = *put; }, tr("Move a contact line's mast"));
}

std::string CatenaryTools::set_mast(const ObjectKey& key, const std::size_t mast, const track::TrackSide side, const double away) {
    const auto* line = line_of(key);
    if (!line || mast >= line->supports.size()) return tr("Not a contact line.");
    return edit(
        key,
        [&](scene::Object&, track::TrackCatenary& l) {
            auto& support = l.supports[mast];
            support.side = side;
            support.away = std::round(std::clamp(away, track::catenary_away_least, track::catenary_away_most) * 100.0) / 100.0;
            support.held = support.held || (mast != 0 && mast + 1 != l.supports.size());
        },
        tr("Move a contact line's mast"));
}

std::string CatenaryTools::free_mast(const ObjectKey& key, const std::size_t mast) {
    const auto* line = line_of(key);
    if (!line || mast >= line->supports.size() || line->supports.size() < 2) return tr("Not a contact line.");
    auto held = line->supports;
    held[mast].held = false;
    std::erase_if(held, [](const auto& support) { return !support.held; });
    auto laid = lay(spot(line->supports.front()), spot(line->supports.back()), catenary_settings(*line), held, key.id);
    if (!laid.ok()) return catenary_problem_text(laid);
    return edit(key, [&](scene::Object&, track::TrackCatenary& l) { l.supports = std::move(laid.supports); }, tr("Place a contact line's masts again"));
}

// ---- The picture ----

void CatenaryTools::leave() {
    if (!start_) taken_.reset();
    grab_.reset();
    point_grab_.reset();
    chain_.clear();
    preview_.reset();
    mast_.reset();
    has_mouse_ = false;
    line_.clear();
}

void CatenaryTools::forget() {
    start_.reset();
    leave();
    shown_.clear();
    ground_.reset();
    ways_.reset();
}

void CatenaryTools::draw_chosen(const ImVec2 pos, const ImVec2 size) {
    auto* world = objects_.frame_.world;
    const auto picture = picture_of(objects_.frame_.frame->edit_camera, pos, size);
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
    for (const auto& key : world->choice()) {
        scene::Object* object = nullptr;
        if (!line_of(key, &object) || !object->active_in_hierarchy()) continue;
        const auto& now = shown(*object);
        draw_wires(list, picture, now.posts.posts, now.form, colour_chosen);
        for (const auto& post : now.posts.posts)
            if (const auto at = picture.at(pole_of(post, now.form).foot); at && glm::length(post.pose.position - picture.eye) < shown_within)
                list->AddCircleFilled(*at, 3.0f, colour_chosen);
    }
    list->PopClipRect();
}

bool CatenaryTools::escape() {
    if (point_grab_) {
        point_grab_.reset();
        return true;
    }
    if (!chain_.empty()) {
        chain_.clear();
        return true;
    }
    if (const auto key = mast_ && !grab_ ? chosen() : std::nullopt; key && line_of(*key)->supports.size() > 1) {
        mast_.reset();
        return true;
    }
    return (grab_ || start_) && line_key(false);
}

bool CatenaryTools::line_key(const bool again) {
    if (objects_.frame_.tool != Tool::track_objects || objects_.placing != TrackPlacing::catenary) return false;
    if (grab_ || point_grab_) {
        if (!again) grab_.reset(), point_grab_.reset();
        return true;
    }
    // "Hang": the first mast let go; past it the last span goes with the project's step.
    if (!again && !chain_.empty()) {
        chain_.pop_back();
        return chain_.empty();
    }
    if (again) {
        if (!taken_) return start_.has_value();
        start_ = std::exchange(taken_, std::nullopt);
    } else {
        taken_ = std::exchange(start_, std::nullopt);
        if (!taken_) return false; // the project's step goes first now
    }
    preview_.reset();
    return true;
}

void CatenaryTools::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered, const std::optional<glm::dvec3>& cursor) {
    has_mouse_ = false;
    line_.clear();
    auto* world = objects_.frame_.world;
    auto* s = objects_.track_scene();
    if (!world || !s || !objects_.frame_.frame) return;
    const auto& io = ImGui::GetIO();
    const auto picture = picture_of(objects_.frame_.frame->edit_camera, pos, size);
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
    struct Clip {
        ImDrawList* list;
        ~Clip() { list->PopClipRect(); }
    } clip{list};
    const auto say = [&](const std::string& text) {
        line_ = text;
        label_at(list, io.MousePos, text);
    };
    const bool click = hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt;
    const auto place = cursor ? objects_.track_place(*cursor, objects_.reach) : std::nullopt;
    const auto on_rails = [](const track::TrackPose& pose) { return pose.position + glm::dvec3{0.0, track::catenary_rail_top, 0.0}; };

    // The rails under the start gone meanwhile (another tool, an undo).
    if (start_) {
        const auto* object = s->find(start_->track);
        const auto path = object ? track::track_path(*object, start_->path, objects_.pieces()) : std::nullopt;
        if (!path || start_->distance > path->length + 1.0) {
            start_.reset();
            preview_.reset();
            look::toast(look::Icon::info, tr("The rails where the line started are gone: start again."));
        }
    }

    // The stretches: the mast under the mouse, the chosen one's wires and ends.
    const auto key = chosen();
    if (key != mast_of_) mast_.reset();
    mast_of_ = key;
    if (key && line_of(*key)->supports.size() == 1) mast_ = 0; // the one there is
    const bool busy = grab_ || start_ || point_grab_;
    float nearest = pole_pixels;
    std::optional<std::pair<ObjectKey, std::size_t>> under; // a stretch's mast (its support's index)
    for (const auto* object : s->ordered()) {
        if (!track::is_catenary_object(*object) || !object->active_in_hierarchy()) continue;
        const ObjectKey of{SceneKey::track_scene(), object->id()};
        const auto& now = shown(*object);
        const auto& posts = now.posts.posts;
        const bool taken = key == of;
        if (taken && !grab_) draw_wires(list, picture, posts, now.form, colour_chosen);
        for (std::size_t i = 0; i < posts.size(); ++i) {
            if (glm::length(posts[i].pose.position - picture.eye) > shown_within) continue;
            const auto pole = pole_of(posts[i], now.form);
            const auto index = now.posts.of[i];
            const bool end = posts.size() > 1 && (i == 0 || i + 1 == posts.size());
            const bool held = taken && mast_ == index;
            if (taken && !grab_) {
                if (held) draw_pole(list, picture, pole, colour_chosen, true);
                if (const auto at = picture.at(on_rails(posts[i].pose)); at && end) draw_end(list, *at, colour_chosen, false);
                if (const auto at = picture.at(pole.foot); at && !end)
                    list->AddCircleFilled(*at, held ? 5.0f : 3.0f, object->get<track::TrackCatenary>()->supports[index].held ? colour_new : colour_chosen);
            }
            float ring = 1e9f;
            if (mode == CatenaryMode::hang && (end || posts.size() == 1)) // the wires may go on from it
                if (const auto at = picture.at(track::messenger_place(posts[i], now.form))) {
                    ring = pixels_between(*at, io.MousePos) - 5.5f;
                    list->AddCircleFilled(*at, 4.5f, colour_edge);
                    list->AddCircle(*at, 5.5f, colour_white, 0, 2.0f);
                }
            if (!hovered || busy) continue;
            float pixels = (std::min)(ring, pixels_to(picture, pole, io.MousePos));
            if (taken && end)
                if (const auto at = picture.at(on_rails(posts[i].pose))) pixels = (std::min)(pixels, pixels_between(*at, io.MousePos) - 4.0f);
            if (pixels >= nearest) continue;
            nearest = pixels;
            under = {of, index};
        }
    }

    if (mode != CatenaryMode::hang && !grab_ && !start_ && points_in_picture(hovered, key, say, picture)) {
        has_mouse_ = true;
        return;
    }

    // A mast held: moved along the track; an end: the stretch laid again.
    if (grab_) {
        has_mouse_ = true;
        const auto* line = key ? line_of(*key) : nullptr;
        const bool released = !ImGui::IsMouseDown(ImGuiMouseButton_Left);
        if (!line || grab_->mast >= line->supports.size()) {
            grab_.reset();
            return;
        }
        if (!grab_->dragging && pixels_between(grab_->from, io.MousePos) > drag_pixels) grab_->dragging = true;
        if (!grab_->dragging) {
            const auto& now = shown(*s->find(key->id));
            draw_wires(list, picture, now.posts.posts, now.form, colour_chosen);
            if (released) {
                mast_ = grab_->mast;
                grab_.reset();
            }
            return;
        }
        const auto index = grab_->mast;
        const bool first = index == 0, last = index + 1 == line->supports.size();
        if (!cursor || ((first || last) && !place)) {
            say(trf("No track within %.0f m.", objects_.reach));
            if (released) grab_.reset();
            return;
        }
        if ((first || last) && !line->supports[index].held) {
            const TrackSpot to{place->track, place->path, place->distance};
            const auto from_end = first ? to : spot(line->supports.front()), to_end = last ? to : spot(line->supports.back());
            const auto& now = preview(from_end, to_end, catenary_settings(*line), held_of(*line), key->id);
            draw_line(list, picture, now.posts, track::catenary_form(*line), now.laid.blocked);
            if (const auto at = picture.at(on_rails(place->pose))) draw_end(list, *at, now.laid.ok() ? colour_new : colour_bad, true);
            const auto notes = catenary_notes_text(now.laid);
            say(now.laid.ok() ? laid_text(now.laid) + (notes.empty() ? "" : "\n" + notes) : catenary_problem_text(now.laid));
            if (released) {
                grab_.reset();
                result_ = set_ends(*key, from_end, to_end);
                preview_.reset();
            }
            return;
        }
        std::string error;
        const auto put = moved(*key, index, *cursor, error);
        if (!put) {
            say(error);
            if (released) grab_.reset();
            return;
        }
        auto supports = line->supports;
        supports[index] = *put;
        const auto posts = track::catenary_posts(*s, supports, objects_.pieces(), line).posts;
        const auto form = track::catenary_form(*line);
        draw_wires(list, picture, posts, form, colour_new);
        if (posts.size() == 1) {
            draw_line(list, picture, posts, form, {});
            say(trf("%.2f m from the track's axis", put->away));
        } else if (index < posts.size()) {
            draw_bracket(list, picture, posts[index], form, colour_new);
            draw_pole(list, picture, pole_of(posts[index], form), colour_new, true);
            // The spans beside it, and what they may be there.
            const double before = first ? 0.0 : glm::length(posts[index].pose.position - posts[index - 1].pose.position);
            const double after = index + 1 < posts.size() ? glm::length(posts[index + 1].pose.position - posts[index].pose.position) : 0.0;
            const double most = track::catenary_span_for(posts[index].pose.curvature);
            auto text = first || last ? trf("Span %.0f m", before + after) : trf("Spans %.0f and %.0f m", before, after);
            if ((std::max)(before, after) > most * 1.05 + 0.5) text += "\n" + trf("%.0f m at most there", most);
            say(text);
        }
        if (released) {
            grab_.reset();
            mast_ = index;
            result_ = move_mast(*key, index, *cursor);
        }
        return;
    }

    // A new stretch: from its start to the cursor.
    if (start_) {
        has_mouse_ = hovered;
        if (!place) {
            say(trf("No track within %.0f m.", objects_.reach));
            return;
        }
        const TrackSpot to{place->track, place->path, place->distance};
        const auto& now = preview(*start_, to, next, {}, 0);
        const bool ok = now.laid.ok();
        draw_line(list, picture, now.posts, form_of(next), now.laid.blocked);
        for (const auto& [line, end] : {std::pair{*start_, false}, std::pair{to, true}}) {
            const auto* object = s->find(line.track);
            const auto path = object ? track::track_path(*object, line.path, objects_.pieces()) : std::nullopt;
            if (const auto at = path ? picture.at(on_rails(path->pose(line.distance))) : std::nullopt) draw_end(list, *at, ok || !end ? colour_new : colour_bad, false);
        }
        const auto notes = catenary_notes_text(now.laid);
        say(ok ? laid_text(now.laid) + (notes.empty() ? "" : "\n" + notes) + "\n" + tr("Click: the line's end.") : catenary_problem_text(now.laid));
        if (!click) return;
        if (!ok) {
            result_ = catenary_problem_text(now.laid);
            return;
        }
        std::string error;
        const auto from = *start_;
        const auto done = draw(from, to, next, {}, error);
        result_ = done ? notes : error;
        if (!done) return; // its start stays
        start_.reset();
        preview_.reset();
        return;
    }

    if (mode == CatenaryMode::hang) {
        has_mouse_ = hovered;
        if (hovered) hang_in_picture(click, under, say, picture);
        return;
    }
    if (under) {
        has_mouse_ = true;
        const auto& [of, index] = *under;
        const auto* object = world->find(of);
        const auto count = object->get<track::TrackCatenary>()->supports.size();
        // One alone, or by hand: chosen and held at once.
        const bool at_once = count == 1 || mode == CatenaryMode::mast;
        if (count == 1) {
            say(World::label(*object) + "\n" + tr("Drag it along the track."));
        } else if (key != of && !at_once) {
            say(World::label(*object));
        }
        if (key != of || count == 1) {
            if (key != of && count > 1 && at_once) say(World::label(*object) + "\n" + trf("Mast %zu of %zu", index + 1, count));
            if (!click) return;
            if (key != of) world->choose(std::span(&of, 1));
            if (!at_once) return;
            mast_of_ = of;
            grab_ = Grab{.mast = index, .from = io.MousePos};
            return;
        }
        const bool end = index == 0 || index + 1 == count;
        say((end ? std::string(tr("The line's end")) : trf("Mast %zu of %zu", index + 1, count)) + "\n" + tr("Drag it along the track."));
        if (click) grab_ = Grab{.mast = index, .from = io.MousePos};
        return;
    }
    if (!cursor) return;
    if (!place) {
        say(trf("No track within %.0f m.", objects_.reach));
        return;
    }
    has_mouse_ = hovered;
    if (const auto at = picture.at(on_rails(place->pose))) draw_end(list, *at, colour_new, false);
    if (mode == CatenaryMode::mast) {
        mast_in_picture(click, *cursor, *place, say, picture);
        return;
    }
    say(tr("Click: the line's start."));
    if (click) {
        start_ = TrackSpot{place->track, place->path, place->distance};
        taken_.reset();
        result_.clear();
        world->choose_none();
    }
}

// ---- The window ----

bool CatenaryTools::settings_ui(CatenarySettings& settings, const bool by_hand) {
    bool changed = false;
    look::form_wide(tr("The masts' model"));
    changed = model_field("##catenary_mast", tr("openRTS's own; drag a model here from the Assets window"), settings.mast) || changed;
    if (!changed) (void)points_ui(settings.mast);
    bool by_radius = settings.span == 0.0;
    if (!by_hand) {
        const std::array<std::pair<const char*, CatenarySide>, 3> side_words{
            {{tr("where there is room"), CatenarySide::automatic}, {tr("on the right"), CatenarySide::right}, {tr("on the left"), CatenarySide::left}}};
        look::begin_form("##catenary_form", label_share);
        changed = choice_row(tr("The masts stand"), "##catenary_side", side_words, settings.side) || changed;
        look::end_form();
        if (look::checkbox(tr("Spans by the curves' radius"), &by_radius)) {
            settings.span = by_radius ? 0.0 : 50.0;
            changed = true;
        }
    }
    look::begin_form("##catenary_spans", label_share);
    if (!by_hand && !by_radius) changed = number_row(tr("The longest span, m"), "##catenary_span", settings.span, 5.0, 10.0, "%.0f") || changed;
    const bool by_points = points_of(settings.mast).has_value(); // the wires' heights are the model's
    if (!by_points) changed = number_row(tr("The wire over the rails, m"), "##catenary_height", settings.height, 0.05, 0.25, "%.2f") || changed;
    look::end_form();
    if (!ImGui::CollapsingHeader((std::string(tr("More")) + "###catenary_more").c_str())) return changed;
    const std::array<std::pair<const char*, CatenaryCurrent>, 3> current_words{{{tr("alternating, 25 kV"), CatenaryCurrent::alternating},
                                                                                {tr("direct, 3 kV"), CatenaryCurrent::direct},
                                                                                {tr("no current"), CatenaryCurrent::none}}};
    look::begin_form("##catenary_more_form", label_share);
    changed = choice_row(tr("The current"), "##catenary_current", current_words, settings.current) || changed;
    const std::array<std::pair<const char*, std::uint32_t>, 3> wire_words{{{tr("by the current"), 0u}, {tr("one"), 1u}, {tr("two"), 2u}}};
    changed = choice_row(tr("Contact wires"), "##catenary_wires", wire_words, settings.wires) || changed;
    if (!by_points) changed = number_row(tr("The messenger wire over the contact one, m"), "##catenary_drop", settings.drop, 0.1, 0.5, "%.2f") || changed;
    if (!by_hand) changed = number_row(tr("From the track's axis to the masts, m"), "##catenary_away", settings.away, 0.1, 0.5, "%.2f") || changed;
    if (!settings.mast.empty()) changed = number_row(tr("The model turned, degrees"), "##catenary_turn", settings.mast_turn, 90.0, 180.0, "%.0f") || changed;
    look::end_form();
    if (!settings.mast.empty()) changed = look::checkbox(tr("openRTS's brackets on the model"), &settings.brackets) || changed;
    return changed;
}

void CatenaryTools::mast_ui(const ObjectKey& key, const track::TrackCatenary& line) {
    const bool alone = line.supports.size() == 1;
    if (!alone && (!mast_ || *mast_ >= line.supports.size())) return;
    const auto index = alone ? 0 : *mast_;
    const auto& support = line.supports[index];
    ImGui::PushID("mast");
    struct Pop {
        ~Pop() { ImGui::PopID(); }
    } pop;
    if (!alone) ImGui::SeparatorText(trf("Mast %zu of %zu", index + 1, line.supports.size()).c_str());
    auto side = support.side;
    const std::array<std::pair<const char*, track::TrackSide>, 2> side_words{
        {{tr("on the right"), track::TrackSide::right}, {tr("on the left"), track::TrackSide::left}}};
    double away = support.away;
    look::begin_form("##mast_form", label_share);
    bool given = !alone && choice_row(tr("It stands"), "##mast_side", side_words, side);
    given = number_row(tr("From the track's axis, m"), "##mast_away", away, 0.1, 0.5, "%.2f") || given;
    look::end_form();
    if (alone && look::button(look::Icon::convert, tr("To the track's other side"))) {
        side = side == track::TrackSide::left ? track::TrackSide::right : track::TrackSide::left;
        given = true;
    }
    if (given) {
        result_ = set_mast(key, index, side, away);
        if (alone) next.away = line_of(key)->supports.front().away; // the next one like it
        return;
    }
    if (alone) return;
    // Its own model, not the line's.
    auto own = track::catenary_mast(line, support);
    std::string model = support.own ? own.model : std::string();
    look::form_wide(tr("Its own model"));
    if (model_field("##own_mast", support.own ? tr("openRTS's own") : tr("as the line's"), model)) {
        own = track::CatenaryMast{.model = model};
        if (const auto points = points_of(model)) own.messenger_at = points->messenger, own.contact_at = points->contact;
        result_ = set_mast_look(key, index, own);
        return;
    }
    if (support.own && !own.model.empty()) {
        if (points_ui(own.model)) return;
        look::begin_form("##own_form", label_share);
        bool changed = number_row(tr("The model turned, degrees"), "##own_turn", own.turn, 90.0, 180.0, "%.0f");
        look::end_form();
        changed = look::checkbox(tr("openRTS's brackets on the model"), &own.brackets) || changed;
        if (changed) {
            result_ = set_mast_look(key, index, own);
            return;
        }
    }
    if (index == 0 || index + 1 == line.supports.size())
        if (bool stays = support.on_bracket; look::checkbox(tr("The wires end on its bracket"), &stays)) {
            result_ = set_on_bracket(key, index, stays);
            return;
        }
    if (support.held && !catenary_by_hand(line)) {
        if (look::button(look::Icon::undo, tr("Back to its own place"))) {
            result_ = free_mast(key, index);
            mast_.reset();
            return;
        }
        ui::same_line_if_fits(look::button_width(look::Icon::none, tr("Take it out")));
    }
    if (look::button(look::Icon::none, tr("Take it out"))) {
        result_ = take_mast(key, index, true);
        return;
    }
    ui::same_line_if_fits(look::button_width(look::Icon::trash, tr("Delete the mast")));
    if (look::button(look::Icon::trash, tr("Delete the mast"))) result_ = take_mast(key, index, false);
}

void CatenaryTools::draw_ui() {
    auto* world = objects_.frame_.world;
    auto* s = objects_.track_scene();
    if (!world || !s) return;
    ImGui::SeparatorText(tr("Contact lines"));
    {
        const std::pair<const char*, CatenaryMode> modes[] = {
            {tr("A stretch"), CatenaryMode::stretch}, {tr("A mast"), CatenaryMode::mast}, {tr("Hang the wires"), CatenaryMode::hang}};
        for (std::size_t i = 0; i < std::size(modes); ++i) {
            const auto& [label, value] = modes[i];
            if (i > 0) ui::same_line_if_fits(look::button_width(look::Icon::none, label));
            if (look::button(look::Icon::none, label, {.selected = mode == value}) && mode != value) {
                mode = value;
                start_.reset();
                leave();
                result_.clear();
            }
        }
    }
    const auto key = chosen();
    std::vector<const scene::Object*> lines;
    for (const auto* object : s->ordered())
        if (track::is_catenary_object(*object)) lines.push_back(object);
    if (lines.empty()) {
        ui::wrapped_hint(mode == CatenaryMode::stretch ? tr("Click the track where the line starts, then where it ends.")
                         : mode == CatenaryMode::mast  ? tr("Click by the track: a mast stands there.")
                                                       : tr("No masts yet: place them first."));
    } else {
        const float row = ImGui::GetTextLineHeightWithSpacing();
        const float height = row * static_cast<float>(std::clamp<std::size_t>(lines.size(), 2, 8)) + ImGui::GetStyle().ScrollbarSize + 6.0f;
        constexpr ImGuiTableFlags flags = ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter;
        if (ImGui::BeginTable("##catenaries", 2, flags, {0.0f, height})) {
            ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("length", ImGuiTableColumnFlags_WidthFixed);
            for (const auto* object : lines) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::PushID(static_cast<int>(object->id() & 0x7FFFFFFFu));
                const ObjectKey of{SceneKey::track_scene(), object->id()};
                if (ImGui::Selectable(World::label(*object).c_str(), key == of, ImGuiSelectableFlags_SpanAllColumns)) {
                    start_.reset();
                    taken_.reset();
                    grab_.reset();
                    world->choose(std::span(&of, 1));
                    camera_over(objects_.frame_, object->transform().position, 120.0);
                }
                ImGui::PopID();
                ImGui::TableSetColumnIndex(1);
                if (object->get<track::TrackCatenary>()->supports.size() > 1) ImGui::TextDisabled("%s", length_text(shown(*object).length).c_str());
            }
            ImGui::EndTable();
        }
    }
    scene::Object* object = nullptr;
    const auto* line = key ? line_of(*key, &object) : nullptr;
    if (!line) {
        if (mode != CatenaryMode::hang) {
            const bool mast = mode == CatenaryMode::mast;
            ImGui::SeparatorText(mast ? tr("A new mast") : tr("A new line"));
            bool changed = false;
            if (mast) {
                look::begin_form("##new_mast", label_share);
                changed = number_row(tr("From the track's axis, m"), "##new_away", next.away, 0.1, 0.5, "%.2f");
                look::end_form();
            }
            if (settings_ui(next, mast) || changed) next = clamped(next);
        } else if (!lines.empty()) {
            ui::wrapped_hint(tr("Click the masts in turn: the wires hang between them."));
        }
        if (!result_.empty()) ui::wrapped_text(result_.c_str());
        return;
    }
    ImGui::PushID(static_cast<int>(key->id & 0x7FFFFFFFu));
    struct Pop {
        ~Pop() { ImGui::PopID(); }
    } pop;
    const bool alone = line->supports.size() == 1, by_hand = catenary_by_hand(*line);
    ImGui::SeparatorText(alone ? tr("The chosen mast") : tr("The chosen line"));
    std::string name = object->name;
    look::begin_form("##catenary_name_form", label_share);
    look::form_row(tr("Name"));
    const bool named = text_field("##catenary_name", name);
    look::end_form();
    if (named) {
        result_ = set_name(*key, name);
        return;
    }
    auto& now = const_cast<Shown&>(shown(*object));
    if (!alone) ui::wrapped_text(trf("%zu masts, %s", line->supports.size(), length_text(now.length).c_str()).c_str());
    if (!now.faults_found && !world->stepping()) {
        now.faults = faults(*key);
        now.faults_found = true;
    }
    for (std::size_t i = 0; i < now.faults.size() && i < 4; ++i) look::note(look::Icon::error, fault_text(now.faults[i]).c_str(), look::Tone::bad);
    if (now.faults.size() > 4) ui::wrapped_hint(trf("%zu more", now.faults.size() - 4).c_str());
    if (!now.faults.empty() && look::button(look::Icon::pin, tr("Show the place"))) camera_over(objects_.frame_, now.faults.front().position);
    if (!by_hand) {
        if (look::button(look::Icon::refresh, tr("Place the masts again"))) {
            result_ = lay_again(*key);
            return;
        }
        ui::same_line_if_fits(look::button_width(look::Icon::trash, tr("Delete")));
    }
    if (look::button(look::Icon::trash, tr("Delete"))) {
        world->destroy(std::span(&*key, 1));
        return;
    }
    // The chosen mast before all the line's: what is pointed at.
    const auto steps = world->track_revision();
    mast_ui(*key, *line);
    if (world->track_revision() != steps) return;
    if (!alone && mast_) ImGui::SeparatorText(tr("All the line's masts"));
    auto settings = catenary_settings(*line);
    if (settings_ui(settings, by_hand)) {
        result_ = set_settings(*key, settings);
        // The next one like it.
        if (result_.empty()) next = clamped(settings);
        return;
    }
    if (!result_.empty()) ui::wrapped_text(result_.c_str());
}

json5::Value CatenaryTools::settings_json() const { return settings_value(next); }

void CatenaryTools::load_settings(const json5::Value& value) {
    if (value.is_object()) next = settings_from(value, next);
}

// ---- MCP ----

json5::Value CatenaryTools::describe(const ObjectKey& key, const bool details) {
    scene::Object* object = nullptr;
    const auto* line = line_of(key, &object);
    if (!line) return mcp::null_value();
    const auto& now = shown(*object);
    std::vector<std::pair<std::string, json5::Value>> members{{"id", mcp::number_value(static_cast<double>(key.id))},
                                                              {"name", mcp::string_value(object->name)},
                                                              {"masts", mcp::number_value(static_cast<double>(line->supports.size()))},
                                                              {"length_m", mcp::number_value(now.length)}};
    if (!line->supports.empty()) {
        members.emplace_back("start", place_value(line->supports.front().place));
        members.emplace_back("end", place_value(line->supports.back().place));
    }
    members.emplace_back("settings", settings_value(catenary_settings(*line)));
    if (details) {
        std::vector<json5::Value> masts;
        const auto& posts = now.posts.posts;
        std::vector<const CatenaryPost*> by_mast(line->supports.size(), nullptr);
        for (std::size_t i = 0; i < posts.size(); ++i) by_mast[now.posts.of[i]] = &posts[i];
        for (std::size_t i = 0; i < line->supports.size(); ++i) {
            const auto& support = line->supports[i];
            std::vector<std::pair<std::string, json5::Value>> mast{{"mast", mcp::number_value(static_cast<double>(i + 1))},
                                                                   {"place", place_value(by_mast[i] ? track::mast_place(*by_mast[i], now.form) : support.place)},
                                                                   {"side", mcp::string_value(support.side == track::TrackSide::left ? "left" : "right")},
                                                                   {"away", mcp::number_value(support.away)},
                                                                   {"held", mcp::boolean_value(support.held)},
                                                                   {"on_bracket", mcp::boolean_value(support.on_bracket)},
                                                                   {"track", mcp::number_value(static_cast<double>(support.track.id))},
                                                                   {"path", mcp::number_value(support.path)},
                                                                   {"distance", mcp::number_value(support.distance)}};
            if (by_mast[i] && i > 0 && by_mast[i - 1])
                mast.emplace_back("span_m", mcp::number_value(glm::length(by_mast[i]->pose.position - by_mast[i - 1]->pose.position)));
            const auto its = track::catenary_mast(*line, support);
            if (support.own) mast.emplace_back("model", mcp::string_value(its.model));
            if (by_mast[i]) {
                const auto wire = [&](const glm::dvec3& at) {
                    const auto p = track::on_mast(*by_mast[i], now.form, at);
                    return mcp::array_value({mcp::number_value(std::round(p.x * 100.0) / 100.0), mcp::number_value(std::round(p.y * 100.0) / 100.0)});
                };
                mast.emplace_back("messenger_at", wire(track::messenger_place(*by_mast[i], now.form)));
                mast.emplace_back("contact_at", wire(track::contact_place(*by_mast[i], now.form)));
            }
            masts.push_back(mcp::object_value(std::move(mast)));
        }
        members.emplace_back("masts_list", mcp::array_value(std::move(masts)));
    }
    std::vector<json5::Value> problems;
    for (const auto& fault : faults(key)) {
        const auto [message, arguments] = track::catenary_fault_text(fault);
        problems.push_back(mcp::object_value({{"message", mcp::string_value(filled(message, arguments))}, {"place", place_value(fault.position)}}));
    }
    members.emplace_back("problems", mcp::array_value(std::move(problems)));
    return mcp::object_value(std::move(members));
}

void CatenaryTools::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    using Properties = std::vector<std::pair<std::string, json5::Value>>;
    const auto off = [this]() -> std::optional<mcp::ToolResult> {
        auto* world = objects_.frame_.world;
        if (!world || !world->active()) return mcp::text_result("the live world is off: open the project whose built route the game shows", true);
        if (world->stepping()) return mcp::text_result("a gesture is under way in the editor: try again", true);
        return std::nullopt;
    };
    const auto line_key = [this](const json5::Value& args) -> std::optional<ObjectKey> {
        const auto* id = args.find("id");
        if (!id || !id->is_number()) return std::nullopt;
        const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(id->number)};
        return line_of(key) ? std::optional{key} : std::nullopt;
    };
    const auto point_from = [](const json5::Value* value, std::string& error) -> std::optional<glm::dvec3> {
        for (const char* needed : {"tile_x", "tile_z", "x", "z"})
            if (const auto* v = value && value->is_object() ? value->find(needed) : nullptr; !v || !v->is_number()) {
                error = "a place: {tile_x, tile_z, x, z} needed";
                return std::nullopt;
            }
        return route_metres({static_cast<std::int32_t>(number_of(value->find("tile_x"), 0)), static_cast<std::int32_t>(number_of(value->find("tile_z"), 0)),
                             number_of(value->find("x"), 0), number_of(value->find("y"), 0), number_of(value->find("z"), 0)});
    };
    // The track nearest a tool's place.
    const auto spot_from = [this, point_from](const json5::Value* value, const double reach, std::string& error) -> std::optional<TrackSpot> {
        const auto place = point_from(value, error);
        if (!place) return std::nullopt;
        auto found = objects_.track_place(*place, reach);
        if (const auto only = only_track(*value)) {
            found.reset();
            for (const auto& near_one : track::track_places_within(objects_.index(), *place, reach))
                if (near_one.track == only) {
                    found = near_one; // nearest first
                    break;
                }
        }
        if (!found) {
            error = "no track within " + std::to_string(static_cast<int>(reach)) + " m of a place";
            return std::nullopt;
        }
        return TrackSpot{found->track, found->path, found->distance};
    };
    const auto result = [](json5::Value value) { return mcp::text_result(json5::write(value, {.strict = true})); };
    const auto place_schema = typed_schema("object", "A route place on the track {tile_x, tile_z, x, z}, track: a track object's id, that one alone.");
    const auto id_schema = typed_schema("integer", "The line's id in the track scene (contact_lines).");
    const auto reach_schema = typed_schema("number", "The track found within these metres (25 default).");
    const Properties settings_schema{
        {"mast", typed_schema("string", "The masts' model, a file of the route or the installation (empty: openRTS's own).")},
        {"mast_turn", typed_schema("number", "The model's turn, degrees.")},
        {"brackets", typed_schema("boolean", "openRTS's own brackets on the model's masts.")},
        {"side", typed_schema("string", "The masts' side of the way from the start to the end: automatic (where there is room), right, left.")},
        {"span", typed_schema("number", "The longest span, m (0: by the curves' radius, 65 m on the straight).")},
        {"height", typed_schema("number", "The contact wire over the rail heads, m (5.75 to 6.8, 6.25 default).")},
        {"away", typed_schema("number", "From the track's axis to the masts' near face, m (3.1 to 5.7, 3.3 default).")},
        {"drop", typed_schema("number", "The messenger wire over the contact one at the masts, m (1.8 default).")},
        {"current", typed_schema("string", "What the wires carry: alternating (25 kV), direct (3 kV), none.")},
        {"wires", typed_schema("integer", "Contact wires: 1, 2, 0 by the current (direct: two).")}};
    const auto with_settings = [&](Properties properties) {
        properties.insert(properties.end(), settings_schema.begin(), settings_schema.end());
        return properties;
    };

    endpoint.add_tool({
        .name = "contact_lines",
        .title = "The contact lines",
        .description = "The track scene's contact lines (docs/editor.md, \"Contact line\"): each stretch's id, name, masts, length_m, start and end, "
                       "settings (mast, side, span, height, away, drop, current, wires) and problems (no rails under a mast, a mast in a track's "
                       "clearance, a span too long). One mast: it stands alone, no wires on it (contact_mast_place, contact_line_hang). id: that one alone, with "
                       "masts_list (each mast's place, side, away, held: put by hand, the track object, path and distance it is kept by, span_m from the one "
                       "before; messenger_at, contact_at: where the wires are, [m from the mast's axis towards the track, m over the rail heads]; model: its own, "
                       "not the line's; on_bracket: at the line's end its wires stay on the bracket).",
        .input_schema = object_schema({{"id", id_schema}}),
        .call =
            [this, off, line_key, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                std::vector<json5::Value> lines;
                if (args.find("id")) {
                    const auto key = line_key(args);
                    if (!key) return reply(mcp::text_result("no contact line of that id", true));
                    lines.push_back(describe(*key, true));
                } else if (auto* s = objects_.track_scene()) {
                    for (const auto* object : s->ordered())
                        if (track::is_catenary_object(*object)) lines.push_back(describe({SceneKey::track_scene(), object->id()}, false));
                }
                reply(result(mcp::object_value({{"lines", mcp::array_value(std::move(lines))}})));
            },
    });
    endpoint.add_tool({
        .name = "contact_line_draw",
        .title = "Draw a contact line",
        .description = "A stretch of contact line made (one step of the undo): from the track nearest `start` to the track nearest `end`, along the "
                       "rails without a turn back. The masts place themselves: spans by the curves' radius, none on a turnout or a crossing nor in "
                       "another track's clearance, behind a platform; the first and the last anchor the wires. Settings not given are the tool's "
                       "own. Answers the line (contact_lines) with notes (tracks on both sides, spans too long). Deleted as any object "
                       "(objects_edit).",
        .input_schema = object_schema(with_settings({{"start", place_schema}, {"end", place_schema}, {"name", typed_schema("string", "Its name.")}, {"reach", reach_schema}}),
                                      {"start", "end"}),
        .changes = true,
        .call =
            [this, off, spot_from, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                const double reach = std::clamp(number_of(args.find("reach"), 25.0), 0.1, 1000.0);
                std::string error;
                const auto from = spot_from(args.find("start"), reach, error);
                const auto to = from ? spot_from(args.find("end"), reach, error) : std::nullopt;
                if (!to) return reply(mcp::text_result(error, true));
                const auto settings = settings_from(args, next);
                const auto notes = catenary_notes_text(lay(*from, *to, settings));
                const auto key = draw(*from, *to, settings, string_of(args.find("name")), error);
                if (!key) return reply(mcp::text_result(error, true));
                auto value = describe(*key, true);
                if (!notes.empty()) value.members.emplace_back("notes", mcp::string_value(notes));
                reply(result(std::move(value)));
            },
    });
    endpoint.add_tool({
        .name = "contact_line_edit",
        .title = "Change a contact line",
        .description = "A contact line changed (one step each of the undo): name; its settings; start, end: moved to the track nearest these places; "
                       "again: its masts placed again. The masts put by hand stay where they are. Answers the line.",
        .input_schema = object_schema(with_settings({{"id", id_schema},
                                                     {"name", typed_schema("string", "Its name.")},
                                                     {"start", place_schema},
                                                     {"end", place_schema},
                                                     {"again", typed_schema("boolean", "The masts placed again.")},
                                                     {"reach", reach_schema}}),
                                      {"id"}),
        .changes = true,
        .call =
            [this, off, line_key, spot_from, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                const auto key = line_key(args);
                if (!key) return reply(mcp::text_result("no contact line of that id", true));
                const double reach = std::clamp(number_of(args.find("reach"), 25.0), 0.1, 1000.0);
                std::string error;
                const auto* line = line_of(*key);
                if (args.find("start") || args.find("end")) {
                    if (line->supports.size() < 2) return reply(mcp::text_result("the line has no masts: draw it again", true));
                    auto from = spot(line->supports.front()), to = spot(line->supports.back());
                    for (const auto& [name, end] : {std::pair{"start", &from}, std::pair{"end", &to}})
                        if (const auto* value = args.find(name)) {
                            const auto found = spot_from(value, reach, error);
                            if (!found) return reply(mcp::text_result(error, true));
                            *end = *found;
                        }
                    error = set_ends(*key, from, to);
                }
                if (error.empty()) error = set_settings(*key, settings_from(args, catenary_settings(*line_of(*key))));
                if (const auto* name = args.find("name"); error.empty() && name && name->is_string()) error = set_name(*key, name->string);
                if (error.empty() && bool_of(args.find("again"), false)) error = lay_again(*key);
                if (!error.empty()) return reply(mcp::text_result(error, true));
                reply(result(describe(*key, true)));
            },
    });
    endpoint.add_tool({
        .name = "contact_line_mast",
        .title = "Move a contact line's mast",
        .description = "One mast between a contact line's ends put by hand (one step of the undo): place: to the rails nearest it between its two "
                       "neighbours (one alone, an end put by hand: along the track); side, away: which side of the way and how far from the axis; free: let "
                       "go, the masts placed again; model (\"\": the line's), mast_turn, brackets: its own look; on_bracket: an end's wires stay on its bracket, "
                       "not down to the mast; take_out: out of the stretch, standing alone; delete: gone, the wires close up. Answers the line.",
        .input_schema = object_schema({{"id", id_schema},
                                       {"mast", typed_schema("integer", "The mast's number from 1 (masts_list).")},
                                       {"place", place_schema},
                                       {"side", typed_schema("string", "right or left of the way.")},
                                       {"away", typed_schema("number", "From the track's axis to its near face, m.")},
                                       {"free", typed_schema("boolean", "Let go: placed where it belongs.")},
                                       {"model", typed_schema("string", "Its own model, a file of the route or the installation (empty: as the line's).")},
                                       {"mast_turn", typed_schema("number", "That model's turn, degrees.")},
                                       {"brackets", typed_schema("boolean", "openRTS's own bracket on that model.")},
                                       {"on_bracket", typed_schema("boolean", "At the line's end: the wires end on the bracket.")},
                                       {"take_out", typed_schema("boolean", "Out of the stretch, alone.")},
                                       {"delete", typed_schema("boolean", "Deleted.")}},
                                      {"id", "mast"}),
        .changes = true,
        .call =
            [this, off, line_key, point_from, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                const auto key = line_key(args);
                if (!key) return reply(mcp::text_result("no contact line of that id", true));
                const auto* line = line_of(*key);
                const auto number = number_of(args.find("mast"), 0.0);
                if (number < 1.0 || number > static_cast<double>(line->supports.size())) return reply(mcp::text_result("no mast of that number", true));
                const auto mast = static_cast<std::size_t>(number) - 1;
                std::string error;
                if (const bool keep = bool_of(args.find("take_out"), false); keep || bool_of(args.find("delete"), false)) {
                    std::optional<ObjectKey> alone;
                    if (error = take_mast(*key, mast, keep, &alone); !error.empty()) return reply(mcp::text_result(error, true));
                    auto value = line_of(*key) ? describe(*key, true) : mcp::object_value({});
                    if (alone) value.members.emplace_back("alone", describe(*alone, true));
                    return reply(result(std::move(value)));
                }
                if (bool_of(args.find("free"), false)) {
                    error = free_mast(*key, mast);
                } else {
                    if (const auto* place = args.find("place")) {
                        const auto point = point_from(place, error);
                        if (!point) return reply(mcp::text_result(error, true));
                        if (line->supports.size() > 1 && !line->supports[mast].held && (mast == 0 || mast + 1 == line->supports.size()))
                            return reply(mcp::text_result("an end: contact_line_edit moves it", true));
                        error = move_mast(*key, mast, *point);
                    }
                    if (error.empty() && (args.find("side") || args.find("away"))) {
                        const auto& support = line_of(*key)->supports[mast];
                        const auto side = string_of(args.find("side"));
                        error = set_mast(*key, mast, side == "left" ? track::TrackSide::left : side == "right" ? track::TrackSide::right : support.side,
                                         number_of(args.find("away"), support.away));
                    }
                    if (error.empty() && (args.find("model") || args.find("mast_turn") || args.find("brackets"))) {
                        const auto* now = line_of(*key);
                        auto own = track::catenary_mast(*now, now->supports[mast]);
                        if (const auto model = string_of(args.find("model"), own.model); model != own.model) {
                            own = track::CatenaryMast{.model = model};
                            if (const auto points = points_of(model)) own.messenger_at = points->messenger, own.contact_at = points->contact;
                        }
                        own.turn = number_of(args.find("mast_turn"), own.turn);
                        own.brackets = bool_of(args.find("brackets"), own.brackets);
                        error = set_mast_look(*key, mast, own);
                    }
                    if (const auto* stays = args.find("on_bracket"); error.empty() && stays && stays->is_boolean()) error = set_on_bracket(*key, mast, stays->boolean);
                }
                if (!error.empty()) return reply(mcp::text_result(error, true));
                reply(result(describe(*key, true)));
            },
    });
    add_mast_tools(endpoint, {.off = off,
                              .point = point_from,
                              .spot = spot_from,
                              .read = [this](const json5::Value& args) { return settings_from(args, next); },
                              .place = place_schema,
                              .reach = reach_schema,
                              .settings = settings_schema});
}

} // namespace openrts::editor
