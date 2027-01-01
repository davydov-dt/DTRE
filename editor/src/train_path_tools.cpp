// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "train_path_tools.hpp"

#include "track_object_common.hpp"
#include "track_object_tools.hpp"

#include <openrts/core/core.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/items.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <numbers>
#include <set>

namespace openrts::editor {

namespace json5 = core::json5;
namespace look = ui::look;
using ui::tr;
using ui::trf;
using namespace objects_common;
using track::TrainPathPoint;
using track::TrainPathPointKind;

namespace {

constexpr ImU32 colour_start = IM_COL32(70, 190, 105, 255);
constexpr ImU32 colour_end = IM_COL32(228, 82, 72, 255);
constexpr ImU32 colour_turn = IM_COL32(255, 178, 60, 255);
constexpr ImU32 colour_edge = IM_COL32(8, 14, 22, 150);
constexpr ImU32 colour_others = IM_COL32(150, 190, 255, 120);
constexpr ImU32 colour_white = IM_COL32(255, 255, 255, 255);
constexpr ImU32 colour_dark = IM_COL32(20, 26, 34, 235);
constexpr ImVec4 text_bad{1.0f, 0.42f, 0.38f, 1.0f};
// A station's platform or a siding this near a path's end names it (m).
constexpr double names_within = 400.0;
// The mouse moved this far with the button down is a drag, less a click.
constexpr float drag_pixels = 4.0f;
constexpr float line_pixels = 9.0f; // this near the chosen path's line takes it

// A way's lines in the picture: unbroken stretches of them, each point
// with its place in the lines (the far ones and those a pixel apart left out).
struct Vertex {
    ImVec2 at;
    std::size_t leg = 0, index = 0;
};
using Strips = std::vector<std::vector<Vertex>>;

Strips strips_of(const Picture& picture, const std::vector<std::vector<glm::dvec3>>& lines) {
    Strips out;
    for (std::size_t leg = 0; leg < lines.size(); ++leg) {
        const auto& points = lines[leg];
        std::vector<Vertex> strip;
        const auto flush = [&] {
            if (strip.size() > 1) out.push_back(std::move(strip));
            strip = {};
        };
        for (std::size_t i = 0; i < points.size();) {
            const bool last = i + 1 == points.size();
            if (const auto p = picture.at(points[i])) {
                if (strip.empty() || last || pixels_between(strip.back().at, *p) > 1.5f) strip.push_back({*p, leg, i});
            } else {
                flush();
            }
            if (last) break;
            const double away = glm::length(points[i] - picture.eye);
            i = (std::min)(i + (away > 3000.0 ? 16u : away > 1000.0 ? 4u : 1u), points.size() - 1);
        }
        flush();
    }
    return out;
}

void draw_strips(ImDrawList* list, const Strips& strips, const ImU32 colour, const float width, const bool arrows) {
    std::vector<ImVec2> points;
    for (const auto& strip : strips) {
        points.clear();
        for (const auto& v : strip) points.push_back(v.at);
        const int count = static_cast<int>(points.size());
        if (arrows) list->AddPolyline(points.data(), count, colour_edge, 0, width + 4.0f);
        list->AddPolyline(points.data(), count, colour, 0, width);
        if (!arrows) continue;
        // The way it runs, every 90 pixels.
        float next = 45.0f;
        for (std::size_t i = 1; i < points.size(); ++i) {
            const float length = pixels_between(points[i - 1], points[i]);
            if (length <= 0.0f) continue;
            const ImVec2 along{(points[i].x - points[i - 1].x) / length, (points[i].y - points[i - 1].y) / length};
            for (; next <= length; next += 90.0f) {
                const ImVec2 at{points[i - 1].x + along.x * next, points[i - 1].y + along.y * next};
                const ImVec2 back{at.x - along.x * 5.0f, at.y - along.y * 5.0f};
                const float half = width + 2.0f;
                list->AddTriangleFilled({at.x + along.x * 7.0f, at.y + along.y * 7.0f}, {back.x - along.y * half, back.y + along.x * half},
                                        {back.x + along.y * half, back.y - along.x * half}, colour_white);
            }
            next -= length;
        }
    }
}

// The place of a way's lines nearest the mouse, and how near.
struct NearLine {
    float pixels = 1e9f;
    std::size_t leg = 0;
    glm::dvec3 place{0.0};
};
NearLine nearest_line(const Strips& strips, const std::vector<std::vector<glm::dvec3>>& lines, const ImVec2 mouse) {
    NearLine best;
    for (const auto& strip : strips)
        for (std::size_t i = 1; i < strip.size(); ++i) {
            const auto a = strip[i - 1].at, b = strip[i].at;
            const float x = b.x - a.x, y = b.y - a.y, square = x * x + y * y;
            const float t = square > 0.0f ? std::clamp(((mouse.x - a.x) * x + (mouse.y - a.y) * y) / square, 0.0f, 1.0f) : 0.0f;
            const float d = pixels_between(mouse, {a.x + x * t, a.y + y * t});
            if (d >= best.pixels) continue;
            best.pixels = d;
            best.leg = strip[i].leg;
            const auto& points = lines[best.leg];
            best.place = points[strip[i - 1].index] + (points[strip[i].index] - points[strip[i - 1].index]) * static_cast<double>(t);
        }
    return best;
}

// The marks: a switch passed straight (+) or off it (-), the path's start,
// end, the points between.
void switch_mark(ImDrawList* list, const ImVec2 at, const bool diverging) {
    const ImU32 colour = diverging ? colour_turn : colour_white;
    list->AddCircleFilled(at, 7.5f, colour_dark);
    list->AddCircle(at, 7.5f, colour, 0, 1.5f);
    list->AddLine({at.x - 3.5f, at.y}, {at.x + 3.5f, at.y}, colour, 2.0f);
    if (!diverging) list->AddLine({at.x, at.y - 3.5f}, {at.x, at.y + 3.5f}, colour, 2.0f);
}

void point_mark(ImDrawList* list, const ImVec2 at, const std::size_t index, const std::size_t count, const TrainPathPointKind kind, const bool held) {
    const float grown = held ? 2.0f : 0.0f;
    if (index == 0) {
        list->AddCircleFilled(at, 8.0f + grown, colour_start);
        list->AddCircle(at, 8.0f + grown, colour_white, 0, 2.0f);
        return;
    }
    if (index + 1 == count) {
        const float half = 7.0f + grown;
        list->AddRectFilled({at.x - half, at.y - half}, {at.x + half, at.y + half}, colour_end, 2.0f);
        list->AddRect({at.x - half, at.y - half}, {at.x + half, at.y + half}, colour_white, 2.0f, 0, 2.0f);
        return;
    }
    if (kind == TrainPathPointKind::through) {
        list->AddCircleFilled(at, 5.5f + grown, colour_white);
        list->AddCircle(at, 5.5f + grown, colour_dark, 0, 1.5f);
        return;
    }
    list->AddCircleFilled(at, 9.0f + grown, colour_turn);
    list->AddCircle(at, 9.0f + grown, colour_dark, 0, 1.5f);
    if (kind == TrainPathPointKind::wait) {
        list->AddRectFilled({at.x - 4.0f, at.y - 4.0f}, {at.x - 1.0f, at.y + 4.0f}, colour_dark);
        list->AddRectFilled({at.x + 1.0f, at.y - 4.0f}, {at.x + 4.0f, at.y + 4.0f}, colour_dark);
        return;
    }
    // A turn back: an upturned U with a head.
    list->PathLineTo({at.x - 3.0f, at.y + 5.0f});
    list->PathArcTo({at.x, at.y - 1.0f}, 3.0f, std::numbers::pi_v<float>, std::numbers::pi_v<float> * 2.0f, 8);
    list->PathLineTo({at.x + 3.0f, at.y + 2.0f});
    list->PathStroke(colour_dark, 0, 2.0f);
    list->AddTriangleFilled({at.x + 0.2f, at.y + 1.5f}, {at.x + 5.8f, at.y + 1.5f}, {at.x + 3.0f, at.y + 5.5f}, colour_dark);
}

// Where a way breaks: a ring there, the gap to the other rails.
void break_mark(ImDrawList* list, const Picture& picture, const project::TrainPathProblem& problem) {
    const auto at = picture.at(problem.position);
    if (at) {
        list->AddCircle(*at, 13.0f, colour_edge, 0, 6.0f);
        list->AddCircle(*at, 13.0f, colour_end, 0, 3.0f);
    }
    const auto other = problem.other ? picture.at(*problem.other) : std::nullopt;
    if (at && other) {
        const float length = pixels_between(*at, *other);
        for (float d = 0.0f; d + 6.0f <= length; d += 12.0f) {
            const auto along = [&](const float s) { return ImVec2{at->x + (other->x - at->x) * s / length, at->y + (other->y - at->y) * s / length}; };
            list->AddLine(along(d), along(d + 6.0f), colour_end, 3.0f);
        }
    }
    if (other) list->AddCircle(*other, 7.0f, colour_end, 0, 2.5f);
}

// A name of a path between two named places ("" when it would say nothing).
std::string between(const std::string& start, const std::string& end) {
    return start.empty() || end.empty() || start == end ? std::string() : start + " — " + end;
}

// A form's row with a text field that gives its text when left or Enter is pressed.
bool words_row(const char* label, const char* id, std::string& value) {
    look::form_row(label);
    return text_field(id, value);
}

// A button beside the last one, a row lower where it has no room.
bool button_beside(const look::Icon icon, const char* label, const bool first = false) {
    if (!first) ui::same_line_if_fits(look::button_width(icon, label));
    return look::button(icon, label);
}

const char* kind_key(const TrainPathPointKind kind) {
    return kind == TrainPathPointKind::wait ? "wait" : kind == TrainPathPointKind::back ? "back" : "through";
}

} // namespace

std::string train_path_way_text(const project::TrainPathWay& way) {
    auto text = length_text(way.length);
    if (!way.switches.empty()) {
        const auto diverging = std::count_if(way.switches.begin(), way.switches.end(), [](const auto& s) { return s.diverging; });
        text += ", " + (diverging ? trf("switches: %zu, %zu of them diverging", way.switches.size(), static_cast<std::size_t>(diverging))
                                  : trf("switches: %zu, all straight", way.switches.size()));
    }
    if (way.route.legs.size() > 1) text += ", " + trf("turns back: %zu", way.route.legs.size() - 1);
    return text;
}

std::string train_path_problem_text(const project::TrainPathProblem& problem) {
    return filled(tr(problem.message.c_str()), problem.arguments);
}

// The ways

const std::vector<project::TrainPathFound>& TrainPathTools::ways() { return track_.built().train_paths(objects_.frame_); }

const TrainPathTools::Lines& TrainPathTools::lines(const project::TrainPathFound& path) {
    auto& built = track_.built();
    auto* s = objects_.track_scene();
    const auto* object = s ? s->find(path.object) : nullptr;
    const auto* made = object ? object->get<track::TrackTrainPath>() : nullptr;
    auto& drawn = drawn_[path.object];
    if (!made) {
        drawn = {};
        return drawn.lines;
    }
    if (drawn.generation != built.generation() || drawn.points != made->points) {
        drawn.generation = built.generation();
        drawn.points = made->points;
        const auto finder = path.way.ok() ? built.path_finder(objects_.frame_) : nullptr;
        drawn.lines = finder ? finder->line(path.way) : Lines{};
    }
    return drawn.lines;
}

const TrainPathTools::Preview& TrainPathTools::preview(const std::vector<TrainPathPoint>& points) {
    auto& built = track_.built();
    const auto finder = built.path_finder(objects_.frame_);
    const auto now = std::chrono::steady_clock::now();
    if (preview_ && preview_->generation == built.generation() && preview_->asked == points) return *preview_;
    // A way slow to find (a whole railway's track) is not looked for at
    // every step of the mouse; at a click it is.
    if (preview_ && preview_->took_ms > 8.0 && !ImGui::IsMouseClicked(ImGuiMouseButton_Left)
        && std::chrono::duration<double, std::milli>(now - preview_->at).count() < preview_->took_ms * 4.0)
        return *preview_;
    Preview p;
    p.asked = p.points = points;
    p.way = complete(p.points);
    if (finder && p.way.ok()) p.lines = finder->line(p.way);
    p.generation = built.generation();
    p.at = std::chrono::steady_clock::now();
    p.took_ms = std::chrono::duration<double, std::milli>(p.at - now).count();
    preview_ = std::move(p);
    return *preview_;
}

project::TrainPathWay TrainPathTools::complete(std::vector<TrainPathPoint>& points) {
    using Kind = project::TrainPathProblem::Kind;
    auto& built = track_.built();
    const auto* s = objects_.track_scene();
    const auto finder = s ? built.path_finder(objects_.frame_) : nullptr;
    if (!finder) {
        project::TrainPathWay none;
        none.problem = project::TrainPathProblem{.kind = Kind::not_built, .message = "the track is not built: %s", .arguments = {built.error()}};
        if (!points.empty()) none.problem->position = points.front().place;
        return none;
    }
    const auto pieces = objects_.pieces();
    const auto asked = finder->find(*s, pieces, points);
    if (!asked.problem || asked.problem->kind != Kind::turn) return asked;
    // Past a switch and back: a turn there.
    auto way = asked;
    auto with = points;
    for (int turns = 0; turns < 2 && way.problem && way.problem->kind == Kind::turn && way.problem->turn; ++turns) {
        const auto place = objects_.track_place(*way.problem->turn, 1.0);
        if (!place) break;
        with.insert(with.begin() + static_cast<std::ptrdiff_t>(way.problem->point), track::train_path_point(*place, TrainPathPointKind::back));
        way = finder->find(*s, pieces, with);
    }
    if (way.problem) return asked;
    points = std::move(with);
    return way;
}

const project::TrainPathWay* TrainPathTools::way(const ObjectKey& key) {
    if (!key.scene.track) return nullptr;
    for (const auto& found : ways())
        if (found.object == key.id) return &found.way;
    return nullptr;
}

formats::TrainPath TrainPathTools::file(const ObjectKey& key) {
    const auto* found = way(key);
    const auto finder = track_.built().path_finder(objects_.frame_);
    const auto* object = objects_.frame_.world ? objects_.frame_.world->find(key) : nullptr;
    const auto* path = object ? object->get<track::TrackTrainPath>() : nullptr;
    return found && found->ok() && finder && path ? finder->file(*found, *path, object->name) : formats::TrainPath{};
}

std::optional<ObjectKey> TrainPathTools::first() {
    auto* s = objects_.track_scene();
    if (!s) return std::nullopt;
    std::map<std::string, ObjectKey> by_file;
    for (const auto* object : s->ordered())
        if (const auto* path = object->get<track::TrackTrainPath>()) by_file.emplace(core::fold_case(path->file), ObjectKey{SceneKey::track_scene(), object->id()});
    for (const auto& [file, key] : by_file)
        if (const auto* found = way(key); found && found->ok()) return key;
    return std::nullopt;
}

std::optional<ObjectKey> TrainPathTools::chosen() const {
    auto* world = objects_.frame_.world;
    if (!world) return std::nullopt;
    const auto& choice = world->choice();
    for (auto it = choice.rbegin(); it != choice.rend(); ++it) {
        if (!it->scene.track) continue;
        if (const auto* object = world->find(*it); object && track::is_train_path_object(*object)) return *it;
    }
    return std::nullopt;
}

std::string TrainPathTools::name_near(const glm::dvec3& place) {
    auto* s = objects_.track_scene();
    if (!s) return {};
    std::string best;
    double nearest = names_within;
    for (const auto* object : s->ordered()) {
        const auto* platform = object->get<track::TrackPlatform>();
        const auto* siding = platform ? nullptr : object->get<track::TrackSiding>();
        if (!platform && !siding) continue;
        const auto& name = siding ? siding->name : platform->station.empty() ? platform->name : platform->station;
        const double length = siding ? siding->length : platform->length;
        if (name.empty() || glm::length(object->transform().position - place) > names_within + length) continue;
        // A platform's station before a siding a little nearer.
        double away = 1e9;
        for (const auto& p : objects_.span_line(*object)) away = (std::min)(away, std::hypot(p.x - place.x, p.z - place.z));
        if (siding) away += 100.0;
        if (away >= nearest) continue;
        nearest = away;
        best = name;
    }
    return best;
}

std::vector<std::string> TrainPathTools::own_files() const {
    namespace fs = std::filesystem;
    std::vector<std::string> out;
    const auto* project = objects_.frame_.project;
    if (!project) return out;
    std::error_code ec;
    for (const auto& folder : fs::directory_iterator(project->content(), ec)) {
        if (!folder.is_directory(ec) || lower(core::path_text(folder.path().filename())) != "paths") continue;
        for (const auto& file : fs::directory_iterator(folder.path(), ec))
            if (file.is_regular_file(ec) && lower(core::path_text(file.path().extension())) == ".pat") out.push_back(core::path_text(file.path().stem()));
    }
    std::sort(out.begin(), out.end());
    return out;
}

// The steps

void TrainPathTools::rails_stay(const std::uint64_t before) {
    const auto now = objects_.frame_.world->track_revision();
    track_.built().train_paths_changed(before, now);
    if (objects_.index_revision_ == before) objects_.index_revision_ = now;
}

std::optional<ObjectKey> TrainPathTools::draw(std::vector<TrainPathPoint> points, TrainPathWords words, const std::string& step, std::string& error) {
    auto* world = objects_.frame_.world;
    auto* s = objects_.track_scene();
    if (!world || !world->active() || !s) {
        error = tr("The live world is off: open the project whose built route the game shows.");
        return std::nullopt;
    }
    if (const auto found = complete(points); found.problem) {
        error = train_path_problem_text(*found.problem);
        return std::nullopt;
    }
    const bool named = !words.name.empty();
    if (words.start.empty()) words.start = name_near(points.front().place);
    if (words.end.empty()) words.end = name_near(points.back().place);
    if (!named) words.name = between(words.start, words.end);
    std::set<std::string> names, files;
    for (const auto* object : s->ordered())
        if (track::is_train_path_object(*object)) names.insert(object->name);
    // Another way between the same two stations: with a number.
    for (std::size_t n = 2; !named && !words.name.empty() && names.contains(words.name); ++n)
        if (const auto name = between(words.start, words.end) + " " + std::to_string(n); !names.contains(name)) words.name = name;
    for (std::size_t n = names.size() + 1; words.name.empty(); ++n)
        if (const auto name = trf("Train path %zu", n); !names.contains(name)) words.name = name;
    for (const auto& file : own_files()) files.insert(core::fold_case(file));
    const auto before = world->track_revision();
    const auto key = world->make_object(SceneKey::track_scene(), words.name);
    auto* object = key ? world->find(*key) : nullptr;
    if (!object) {
        error = tr("The track scene did not take a new object.");
        world->cancel();
        return std::nullopt;
    }
    auto& path = object->add<track::TrackTrainPath>();
    path.points = std::move(points);
    path.start_name = words.start;
    path.end_name = words.end;
    path.file = track::free_train_path_file(*s, project::train_path_file_named(words.name), files, key->id);
    track::follow_train_path(*object, objects_.pieces());
    world->changed(SceneKey::track_scene());
    world->commit(step);
    rails_stay(before);
    world->choose(std::span(&*key, 1));
    return key;
}

std::string TrainPathTools::edit(const ObjectKey& key, const std::function<void(scene::Object&, track::TrackTrainPath&)>& change, const std::string& step) {
    auto* world = objects_.frame_.world;
    auto* object = world ? world->find(key) : nullptr;
    auto* path = object ? object->get<track::TrackTrainPath>() : nullptr;
    if (!path) return tr("Not a train path.");
    if (const auto why = world->why_fixed(key); !why.empty()) return why;
    const auto before = world->track_revision();
    world->touch(key);
    change(*object, *path);
    world->changed(key.scene);
    world->commit(step);
    rails_stay(before);
    return {};
}

std::string TrainPathTools::set_points(const ObjectKey& key, std::vector<TrainPathPoint> points, const std::string& step) {
    if (const auto found = complete(points); found.problem) return train_path_problem_text(*found.problem);
    return edit(key, [&](scene::Object&, track::TrackTrainPath& path) { path.points = std::move(points); }, step);
}

std::string TrainPathTools::set_words(const ObjectKey& key, const TrainPathWords& words, const std::string& step) {
    return edit(
        key,
        [&](scene::Object& object, track::TrackTrainPath& path) {
            // A name made of its ends' goes with them.
            const bool made = words.name == object.name && object.name == between(path.start_name, path.end_name);
            path.start_name = words.start;
            path.end_name = words.end;
            object.name = words.name;
            if (const auto name = between(words.start, words.end); made && !name.empty()) object.name = name;
        },
        step);
}

std::string TrainPathTools::set_file(const ObjectKey& key, const std::string& file, const std::string& step) {
    auto* s = objects_.track_scene();
    if (!s) return tr("Not a train path.");
    if (auto why = project::why_not_train_path_file(file); !why.empty()) return why;
    std::set<std::string> files;
    for (const auto& own : own_files()) files.insert(core::fold_case(own));
    if (track::free_train_path_file(*s, file, files, key.id) != file) return trf("%s.pat is another path's.", file.c_str());
    return edit(key, [&](scene::Object&, track::TrackTrainPath& path) { path.file = file; }, step);
}

std::string TrainPathTools::turn_round(const ObjectKey& key, const std::string& step) {
    const auto* s = objects_.track_scene();
    const auto* object = s ? s->find(key.id) : nullptr;
    const auto* path = object && key.scene.track ? object->get<track::TrackTrainPath>() : nullptr;
    if (!path) return tr("Not a train path.");
    const auto finder = track_.built().path_finder(objects_.frame_);
    auto points = finder ? finder->back(*s, objects_.pieces(), path->points) : std::vector<TrainPathPoint>(path->points.rbegin(), path->points.rend());
    return edit(
        key,
        [&](scene::Object& o, track::TrackTrainPath& p) {
            const bool made = !o.name.empty() && o.name == between(p.start_name, p.end_name);
            p.points = std::move(points);
            std::swap(p.start_name, p.end_name);
            if (made) o.name = between(p.start_name, p.end_name);
        },
        step);
}

std::optional<ObjectKey> TrainPathTools::way_back(const ObjectKey& key, std::string name, std::string& error) {
    const auto* s = objects_.track_scene();
    const auto* object = s ? s->find(key.id) : nullptr;
    const auto* path = object && key.scene.track ? object->get<track::TrackTrainPath>() : nullptr;
    const auto finder = track_.built().path_finder(objects_.frame_);
    if (!path || !finder) {
        error = path ? trf("The track is not built: %s", track_.built().error().c_str()) : std::string(tr("Not a train path."));
        return std::nullopt;
    }
    if (name.empty()) name = between(path->end_name, path->start_name);
    if (name.empty()) name = trf("%s, back", object->name.c_str());
    return draw(finder->back(*s, objects_.pieces(), path->points), {name, path->end_name, path->start_name}, tr("The way back"), error);
}

// The picture

std::string TrainPathTools::status() const {
    if (!line_.empty() || !result_.empty()) return line_.empty() ? result_ : line_;
    if (draft_.empty() && chosen()) return tr("Drag the path or its points onto another track; F turns it round");
    return tr("Click the track where the path starts, then where it ends.");
}

void TrainPathTools::leave() {
    if (draft_.empty()) taken_.clear();
    grab_.reset();
    preview_.reset();
    drawn_.clear();
    shown_.clear();
    has_mouse_ = false;
    line_.clear();
}

void TrainPathTools::forget() {
    draft_.clear();
    leave();
}

bool TrainPathTools::turn_key() {
    const auto key = draft_.empty() && !grab_ ? chosen() : std::nullopt;
    if (!key) return false;
    result_ = turn_round(*key, tr("Turn a train path round"));
    return true;
}

bool TrainPathTools::escape() { return (grab_ || !draft_.empty()) && line_key(false); }

bool TrainPathTools::line_key(const bool again) {
    if (objects_.frame_.tool != Tool::track_objects || objects_.placing != TrackPlacing::train_path) return false;
    if (grab_) {
        if (!again) grab_.reset();
        return true;
    }
    if (again) {
        if (taken_.empty()) return !draft_.empty();
        draft_ = std::move(taken_.back());
        taken_.pop_back();
    } else {
        if (draft_.empty()) {
            taken_.clear(); // the project's step goes first now
            return false;
        }
        taken_.push_back(draft_);
        draft_.pop_back();
    }
    preview_.reset();
    return true;
}

void TrainPathTools::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered, const std::optional<glm::dvec3>& cursor) {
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
    const auto ground = [](const glm::dvec3& p) { return p + glm::dvec3{0.0, 0.3, 0.0}; };

    // The scene's paths: the others thin, the chosen one with its switches
    // and points.
    const auto key = chosen();
    const project::TrainPathFound* taken = nullptr;
    const track::TrackTrainPath* path = nullptr;
    NearLine near_line;
    std::optional<ObjectKey> under;                 // another path's end
    float under_pixels = pick_pixels;
    const bool busy = grab_ || !draft_.empty();
    shown_.clear();
    for (const auto& found : ways()) {
        const auto* object = s->find(found.object);
        const auto* made = object ? object->get<track::TrackTrainPath>() : nullptr;
        if (!made) continue;
        if (!found.way.places.empty() && picture.shows(found.way.places.front()) && glm::length(found.way.places.front() - picture.eye) < 1500.0)
            shown_.insert(found.object);
        if (key && found.object == key->id) {
            taken = &found;
            path = made;
            continue;
        }
        draw_strips(list, strips_of(picture, lines(found)), colour_others, 3.0f, false);
        for (std::size_t i = 0; i < found.way.places.size(); ++i) {
            if (i != 0 && i + 1 != found.way.places.size()) continue;
            const auto at = picture.at(ground(found.way.places[i]));
            if (!at || glm::length(found.way.places[i] - picture.eye) > 3000.0) continue;
            point_mark(list, *at, i, found.way.places.size(), TrainPathPointKind::through, false);
            if (const float d = pixels_between(*at, io.MousePos); hovered && !busy && d < under_pixels) {
                under_pixels = d;
                under = ObjectKey{SceneKey::track_scene(), found.object};
            }
        }
        if (!found.way.ok()) break_mark(list, picture, *found.way.problem);
    }
    const auto draw_points = [&](const std::vector<TrainPathPoint>& points, const std::vector<glm::dvec3>& places, const std::optional<std::size_t> held) {
        for (std::size_t i = places.size(); i-- > 0;)
            if (const auto at = picture.at(ground(places[i]))) point_mark(list, *at, i, places.size(), points[i].kind, held == i);
    };
    const auto draw_switches = [&](const project::TrainPathWay& found) {
        for (const auto& w : found.switches)
            if (glm::length(w.position - picture.eye) < 2000.0)
                if (const auto at = picture.at(ground(w.position))) switch_mark(list, *at, w.diverging);
    };
    // A new path's or a changed one's way, or where it breaks.
    const auto draw_preview = [&](const Preview& p) {
        if (p.way.ok()) {
            draw_strips(list, strips_of(picture, p.lines), colour_new, 4.0f, true);
            draw_switches(p.way);
        } else {
            break_mark(list, picture, *p.way.problem);
        }
    };
    std::optional<std::size_t> held; // the chosen path's point under the mouse
    if (taken && path) {
        const auto strips = strips_of(picture, lines(*taken));
        draw_strips(list, strips, colour_chosen, busy ? 2.0f : 4.0f, !busy);
        if (!taken->way.ok()) break_mark(list, picture, *taken->way.problem);
        if (hovered && !busy) {
            float nearest = pick_pixels;
            for (std::size_t i = 0; i < taken->way.places.size(); ++i)
                if (const auto at = picture.at(ground(taken->way.places[i])))
                    if (const float d = pixels_between(*at, io.MousePos); d < nearest) {
                        nearest = d;
                        held = i;
                    }
            if (!held && taken->way.ok()) near_line = nearest_line(strips, lines(*taken), io.MousePos);
        }
        if (!busy) {
            draw_switches(taken->way);
            if (taken->way.places.size() == path->points.size()) draw_points(path->points, taken->way.places, held);
            // Its ends' names by them.
            if (!taken->way.places.empty()) {
                const auto named = [&](const glm::dvec3& where, const std::string& text) {
                    if (const auto at = picture.at(ground(where)); at && glm::length(where - picture.eye) < 3000.0) label_at(list, *at, text);
                };
                if (!held || *held != 0) named(taken->way.places.front(), path->start_name.empty() ? std::string(tr("The path's start")) : path->start_name);
                if ((!held || *held + 1 != taken->way.places.size()) && taken->way.places.size() > 1)
                    named(taken->way.places.back(), path->end_name.empty() ? std::string(tr("The path's end")) : path->end_name);
            }
        }
    }

    // A point held: moved along the track, or let go where it was: a new
    // path from there.
    if (grab_) {
        has_mouse_ = true;
        if (!grab_->dragging && pixels_between(grab_->from, io.MousePos) > drag_pixels) grab_->dragging = true;
        const bool released = !ImGui::IsMouseDown(ImGuiMouseButton_Left);
        if (!path || (!grab_->insert && grab_->index >= path->points.size()) || grab_->index > path->points.size()) {
            grab_.reset();
            return;
        }
        if (!grab_->dragging) {
            if (released) {
                draft_ = {track::train_path_point(grab_->place)};
                taken_.clear();
                grab_.reset();
                world->choose_none();
            }
            return;
        }
        if (!place) {
            say(trf("No track within %.0f m.", objects_.reach));
            if (released) grab_.reset();
            return;
        }
        auto points = path->points;
        const auto index = static_cast<std::ptrdiff_t>(grab_->index);
        auto moved = track::train_path_point(*place);
        if (grab_->insert) {
            points.insert(points.begin() + index, moved);
        } else {
            moved.kind = points[grab_->index].kind;
            moved.wait = points[grab_->index].wait;
            points[grab_->index] = moved;
        }
        const auto& now = preview(points);
        draw_preview(now);
        if (now.way.places.size() == now.points.size()) draw_points(now.points, now.way.places, grab_->index);
        say(now.way.ok() ? train_path_way_text(now.way) : train_path_problem_text(*now.way.problem));
        if (released) {
            const auto step = grab_->insert ? tr("A point put into a train path") : tr("Move a train path's point");
            grab_.reset();
            result_ = set_points(*key, points, step);
            preview_.reset();
        }
        return;
    }

    // A new path: its points so far, the way to the cursor.
    if (!draft_.empty()) {
        has_mouse_ = hovered;
        auto points = draft_;
        if (place) points.push_back(track::train_path_point(*place));
        const bool there = place && glm::length(place->pose.position - draft_.back().place) >= 1.0;
        if (!there) {
            if (draft_.size() > 1) draw_preview(preview(draft_));
            for (std::size_t i = 0; i < draft_.size(); ++i) // its end is to come
                if (const auto at = picture.at(ground(draft_[i].place))) point_mark(list, *at, i, draft_.size() + 1, draft_[i].kind, false);
            say(place ? tr("A click further on ends the path.") : trf("No track within %.0f m.", objects_.reach));
            return;
        }
        const auto& now = preview(points);
        draw_preview(now);
        if (now.way.places.size() == now.points.size()) draw_points(now.points, now.way.places, std::nullopt);
        const bool ok = now.way.ok();
        say(ok ? train_path_way_text(now.way) + "\n" + tr("Click: the end. Shift+click: a point on the way.") : train_path_problem_text(*now.way.problem));
        if (!click) return;
        if (!ok) {
            result_ = train_path_problem_text(*now.way.problem);
            return;
        }
        if (io.KeyShift) {
            draft_ = now.points;
            draft_.back().kind = TrainPathPointKind::through;
            taken_.clear();
            preview_.reset();
            return;
        }
        std::string error;
        const auto done = draw(now.points, {}, tr("Draw a train path"), error);
        result_ = done ? std::string() : error;
        if (!done) return; // its points stay
        draft_.clear();
        taken_.clear();
        preview_.reset();
        return;
    }

    // The chosen path's points and line, then another path's ends.
    if (held || (taken && near_line.pixels < line_pixels)) {
        has_mouse_ = true;
        std::optional<Grab> grab;
        if (held) {
            grab = Grab{.index = *held, .from = io.MousePos};
            const auto count = path->points.size();
            const auto& name = *held == 0 ? path->start_name : path->end_name;
            const auto what = *held == 0 ? tr("The path's start") : *held + 1 == count ? tr("The path's end") : tr("A point on the way");
            say((name.empty() || (*held != 0 && *held + 1 != count) ? std::string(what) : trf("%s: %s", what, name.c_str())) + "\n"
                + tr("Drag it along the track."));
            if (const auto at = objects_.track_place(taken->way.places[*held], 2.0)) grab->place = *at;
            else grab.reset();
        } else if (const auto at = objects_.track_place(near_line.place, 2.0)) {
            // Before the first of its points further on.
            grab = Grab{.index = path->points.size() - 1, .insert = true, .from = io.MousePos, .place = *at};
            const auto spot = track::train_path_point(*at);
            if (const auto finder = track_.built().path_finder(objects_.frame_))
                if (const auto where = finder->locate({{spot.track.id, spot.path, spot.distance}, at->pose}))
                    if (near_line.leg < taken->way.route.legs.size()) {
                        const auto& leg = taken->way.route.legs[near_line.leg];
                        if (const auto along = leg.locate(where->node, where->offset))
                            for (const auto& mark : leg.marks)
                                if (mark.distance >= *along) {
                                    grab->index = mark.point + 1;
                                    break;
                                }
                    }
            if (const auto on = picture.at(ground(at->pose.position))) point_mark(list, *on, 1, 3, TrainPathPointKind::through, true);
            say(tr("Drag the path onto another track."));
        }
        if (click && grab) grab_ = grab;
        return;
    }
    if (under) {
        has_mouse_ = true;
        if (const auto* object = world->find(*under)) say(World::label(*object));
        if (click) world->choose(std::span(&*under, 1));
        return;
    }
    if (!cursor) return;
    if (!place) {
        say(trf("No track within %.0f m.", objects_.reach));
        return;
    }
    has_mouse_ = hovered;
    if (const auto at = picture.at(ground(place->pose.position))) point_mark(list, *at, 0, 2, TrainPathPointKind::through, false);
    say(tr("Click: the path's start."));
    if (click) {
        draft_ = {track::train_path_point(*place)};
        taken_.clear();
        result_.clear();
        world->choose_none();
    }
}

// The window

void TrainPathTools::draw_ui() {
    auto* world = objects_.frame_.world;
    auto* s = objects_.track_scene();
    if (!world || !s) return;
    // The ways as they are now while the tool is on; else as they were.
    const bool live = objects_.frame_.tool == Tool::track_objects && !world->stepping();
    if (live) {
        rows_.clear();
        for (const auto& found : ways()) {
            const auto* object = s->find(found.object);
            rows_.push_back({found.object, object ? World::label(*object) : found.name, found.way.length, found.way.ok()});
        }
    }
    ImGui::SeparatorText(tr("Train paths"));
    if (const auto& error = track_.built().error(); live && !error.empty()) {
        ui::wrapped_text(trf("The track is not built: %s", error.c_str()).c_str());
        return;
    }
    const auto key = chosen();
    if (rows_.empty()) {
        ui::wrapped_hint(tr("Click the track where the path starts, then where it ends."));
    } else {
        const float row = ImGui::GetTextLineHeightWithSpacing();
        const float height = row * static_cast<float>(std::clamp<std::size_t>(rows_.size(), 2, 8)) + ImGui::GetStyle().ScrollbarSize + 6.0f;
        constexpr ImGuiTableFlags flags = ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter;
        if (ImGui::BeginTable("##train_paths", 2, flags, {0.0f, height})) {
            ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("length", ImGuiTableColumnFlags_WidthFixed);
            for (const auto& r : rows_) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::PushID(static_cast<int>(r.id & 0x7FFFFFFFu));
                const ObjectKey of{SceneKey::track_scene(), r.id};
                if (ImGui::Selectable(r.name.c_str(), key == of, ImGuiSelectableFlags_SpanAllColumns)) {
                    draft_.clear();
                    taken_.clear();
                    grab_.reset();
                    world->choose(std::span(&of, 1));
                    if (const auto* found = way(of); found && !found->places.empty() && !shown_.contains(r.id))
                        camera_over(objects_.frame_, found->places.front(), 120.0);
                }
                ImGui::PopID();
                ImGui::TableSetColumnIndex(1);
                if (r.ok) ImGui::TextDisabled("%s", length_text(r.length).c_str());
                else ImGui::TextColored(text_bad, "%s", tr("no way"));
            }
            ImGui::EndTable();
        }
    }
    auto* object = key ? world->find(*key) : nullptr;
    if (object) chosen_ui(*key, *object, *object->get<track::TrackTrainPath>());
    if (!result_.empty()) ui::wrapped_text(result_.c_str());
}

void TrainPathTools::chosen_ui(const ObjectKey& key, scene::Object& object, const track::TrackTrainPath& path) {
    auto* world = objects_.frame_.world;
    ImGui::PushID(static_cast<int>(key.id & 0x7FFFFFFFu));
    struct Pop {
        ~Pop() { ImGui::PopID(); }
    } pop;
    ImGui::SeparatorText(tr("The chosen path"));
    TrainPathWords words{object.name, path.start_name, path.end_name};
    look::begin_form("##path_words", 0.26f);
    bool changed = words_row(tr("Name"), "##path_name", words.name);
    changed = words_row(tr("The start"), "##path_start", words.start) || changed;
    changed = words_row(tr("The end"), "##path_end", words.end) || changed;
    look::end_form();
    if (changed) {
        result_ = set_words(key, words, tr("Change a train path's names"));
        return;
    }
    const auto* found = world->stepping() ? nullptr : way(key);
    if (found && found->ok()) {
        ui::wrapped_text(train_path_way_text(*found).c_str());
    } else if (found) {
        look::note(look::Icon::error, trf("No way: %s", train_path_problem_text(*found->problem).c_str()).c_str(), look::Tone::bad);
        if (look::button(look::Icon::pin, tr("Show the place"))) camera_over(objects_.frame_, found->problem->position);
    }
    if (button_beside(look::Icon::refresh, tr("Turn round (F)"), true)) {
        result_ = turn_round(key, tr("Turn a train path round"));
        return;
    }
    if (button_beside(look::Icon::copy, tr("The way back too"))) {
        std::string error;
        result_.clear();
        if (!way_back(key, {}, error)) result_ = error;
        return;
    }
    if (button_beside(look::Icon::trash, tr("Delete"))) {
        world->destroy(std::span(&key, 1));
        return;
    }
    if (!ImGui::CollapsingHeader((std::string(tr("More")) + "###train_path_more").c_str())) return;
    // The points between its ends: what the train does there.
    const std::pair<const char*, TrainPathPointKind> kinds[] = {
        {tr("runs through"), TrainPathPointKind::through}, {tr("waits"), TrainPathPointKind::wait}, {tr("turns back"), TrainPathPointKind::back}};
    for (std::size_t i = 1; i + 1 < path.points.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ui::wrapped_text(trf("Point %zu", i + 1).c_str());
        auto points = path.points;
        bool given = false;
        const char* now = kinds[points[i].kind == TrainPathPointKind::wait ? 1 : points[i].kind == TrainPathPointKind::back ? 2 : 0].first;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
        if (ImGui::BeginCombo("##kind", now)) {
            for (const auto& [label, kind] : kinds)
                if (ImGui::Selectable(label, points[i].kind == kind) && points[i].kind != kind) {
                    points[i].kind = kind;
                    if (kind == TrainPathPointKind::wait && points[i].wait <= 0.0) points[i].wait = 60.0;
                    given = true;
                }
            ImGui::EndCombo();
        }
        ui::same_line_for(tr("Remove"));
        if (ImGui::Button(tr("Remove"))) {
            points.erase(points.begin() + static_cast<std::ptrdiff_t>(i));
            given = true;
        }
        if (points.size() == path.points.size() && points[i].kind == TrainPathPointKind::wait) {
            double wait = points[i].wait;
            double_row(tr("Waits, s"), "##wait", wait, 10.0, 60.0, "%.0f");
            if (ImGui::IsItemDeactivatedAfterEdit() || (ImGui::IsItemEdited() && !ImGui::IsItemActive())) {
                points[i].wait = std::clamp(wait, 0.0, 65535.0);
                given = given || points[i].wait != path.points[i].wait;
            }
        }
        ImGui::PopID();
        if (given) {
            result_ = set_points(key, std::move(points), tr("Change a train path's point"));
            return;
        }
    }
    auto file = path.file;
    look::begin_form("##path_file_form", 0.40f);
    const bool named = words_row(tr("Its file in PATHS"), "##path_file", file);
    look::end_form();
    if (named) {
        result_ = set_file(key, file, tr("Change a train path's file"));
        return;
    }
    if (const auto files = own_files(); !files.empty()) {
        std::string names;
        for (std::size_t i = 0; i < files.size() && i < 8; ++i) names += (i ? ", " : "") + files[i];
        if (files.size() > 8) names += ", " + trf("%zu more", files.size() - 8);
        ui::wrapped_hint(trf("The project's own .pat files: %s", names.c_str()).c_str());
    }
}

// MCP

json5::Value TrainPathTools::describe(const ObjectKey& key, const bool details) {
    auto* world = objects_.frame_.world;
    const auto* object = world ? world->find(key) : nullptr;
    const auto* path = object ? object->get<track::TrackTrainPath>() : nullptr;
    if (!path) return mcp::null_value();
    std::vector<json5::Value> points;
    const auto* found = way(key);
    for (std::size_t i = 0; i < path->points.size(); ++i) {
        const auto& p = path->points[i];
        std::vector<std::pair<std::string, json5::Value>> point{
            {"place", place_value(found && i < found->places.size() ? found->places[i] : p.place)},
            {"kind", mcp::string_value(i == 0 ? "start" : i + 1 == path->points.size() ? "end" : kind_key(p.kind))}};
        if (p.kind == TrainPathPointKind::wait) point.emplace_back("wait", mcp::number_value(p.wait));
        point.emplace_back("track", mcp::number_value(static_cast<double>(p.track.id)));
        point.emplace_back("path", mcp::number_value(p.path));
        point.emplace_back("distance", mcp::number_value(p.distance));
        points.push_back(mcp::object_value(std::move(point)));
    }
    std::vector<std::pair<std::string, json5::Value>> members{{"id", mcp::number_value(static_cast<double>(key.id))},
                                                              {"name", mcp::string_value(object->name)},
                                                              {"file", mcp::string_value(path->file + ".pat")},
                                                              {"start_name", mcp::string_value(path->start_name)},
                                                              {"end_name", mcp::string_value(path->end_name)},
                                                              {"points", mcp::array_value(std::move(points))},
                                                              {"ok", mcp::boolean_value(found && found->ok())}};
    if (found && found->ok()) {
        members.emplace_back("length_m", mcp::number_value(found->length));
        members.emplace_back("runs", mcp::number_value(static_cast<double>(found->route.legs.size())));
        members.emplace_back("switches", mcp::number_value(static_cast<double>(found->switches.size())));
        if (details) {
            std::vector<json5::Value> switches;
            for (const auto& w : found->switches) {
                const auto* o = object->scene().find(w.object);
                switches.push_back(mcp::object_value({{"object", mcp::number_value(static_cast<double>(w.object))},
                                                      {"name", mcp::string_value(o ? World::label(*o) : std::string())},
                                                      {"place", place_value(w.position)},
                                                      {"distance_m", mcp::number_value(w.distance)},
                                                      {"facing", mcp::boolean_value(w.facing)},
                                                      {"diverging", mcp::boolean_value(w.diverging)}}));
            }
            members.emplace_back("switches_passed", mcp::array_value(std::move(switches)));
        }
    } else if (found) {
        const auto& p = *found->problem;
        std::vector<json5::Value> objects;
        for (const auto id : p.objects) objects.push_back(mcp::number_value(static_cast<double>(id)));
        std::vector<std::pair<std::string, json5::Value>> problem{{"message", mcp::string_value(project::train_path_problem_message(p))},
                                                                  {"place", place_value(p.position)},
                                                                  {"objects", mcp::array_value(std::move(objects))}};
        if (p.other) problem.emplace_back("other_place", place_value(*p.other));
        if (p.turn) problem.emplace_back("turn_place", place_value(*p.turn));
        members.emplace_back("problem", mcp::object_value(std::move(problem)));
    } else {
        members.emplace_back("problem", mcp::object_value({{"message", mcp::string_value("the track is not built: " + track_.built().error())}}));
    }
    return mcp::object_value(std::move(members));
}

void TrainPathTools::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto off = [this]() -> std::optional<mcp::ToolResult> {
        auto* world = objects_.frame_.world;
        if (!world || !world->active()) return mcp::text_result("the live world is off: open the project whose built route the game shows", true);
        if (world->stepping()) return mcp::text_result("a gesture is under way in the editor: try again", true);
        return std::nullopt;
    };
    const auto path_key = [this](const json5::Value& args) -> std::optional<ObjectKey> {
        const auto* id = args.find("id");
        if (!id || !id->is_number()) return std::nullopt;
        const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(id->number)};
        const auto* object = objects_.frame_.world->find(key);
        return object && track::is_train_path_object(*object) ? std::optional{key} : std::nullopt;
    };
    // A point of a tool's: on the track nearest its place.
    const auto point_from = [this](const json5::Value& value, const double reach, std::string& error) -> std::optional<TrainPathPoint> {
        for (const char* needed : {"tile_x", "tile_z", "x", "z"})
            if (const auto* v = value.find(needed); !v || !v->is_number()) {
                error = "a point: {tile_x, tile_z, x, z} needed";
                return std::nullopt;
            }
        const auto place = route_metres({static_cast<std::int32_t>(number_of(value.find("tile_x"), 0)), static_cast<std::int32_t>(number_of(value.find("tile_z"), 0)),
                                         number_of(value.find("x"), 0), number_of(value.find("y"), 0), number_of(value.find("z"), 0)});
        auto found = objects_.track_place(place, reach);
        if (const auto only = only_track(value)) {
            found.reset();
            for (const auto& near_one : track::track_places_within(objects_.index(), place, reach))
                if (near_one.track == only) {
                    found = near_one; // nearest first
                    break;
                }
        }
        if (!found) {
            error = "no track within " + std::to_string(static_cast<int>(reach)) + " m of a point";
            return std::nullopt;
        }
        const auto kind = string_of(value.find("kind"), "through");
        auto point = track::train_path_point(*found, kind == "wait" ? TrainPathPointKind::wait : kind == "back" ? TrainPathPointKind::back : TrainPathPointKind::through);
        point.wait = std::clamp(number_of(value.find("wait"), 60.0), 0.0, 65535.0);
        if (point.kind != TrainPathPointKind::wait) point.wait = 0.0;
        return point;
    };
    const auto result = [](json5::Value value) { return mcp::text_result(json5::write(value, {.strict = true})); };
    const auto place_text = std::string("A route place on the track {tile_x, tile_z, x, z}, track: a track object's id, that one alone.");
    const auto place_schema = typed_schema("object", place_text);
    const auto through_schema = mcp::object_value(
        {{"type", mcp::string_value("array")},
         {"items", typed_schema("object", "{tile_x, tile_z, x, z, kind: through (default), wait (wait: seconds) or back (the train turns there)}.")},
         {"description", mcp::string_value("The points between the start and the end, in order.")}});
    const auto id_schema = typed_schema("integer", "The path's id in the track scene (train_paths).");

    endpoint.add_tool({
        .name = "train_paths",
        .title = "The train paths",
        .description = "The track scene's train paths (docs/editor.md stage 5, \"Train paths\"): each path's id, name, file (the build writes it as "
                       "PATHS/<file>.pat), start and end in words, points (places on the track; the train's rear stands at the start), and its way "
                       "found on the track as the build would build it: ok, length_m, runs (one more than its turns back), switches; or its problem "
                       "(message, place, other_place: the other end of a gap, turn_place). id: that one alone, with switches_passed (each switch's "
                       "place, distance, facing, diverging). files: the project's own .pat files, which the build carries over as they are.",
        .input_schema = object_schema({{"id", id_schema}}),
        .call =
            [this, off, path_key, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                std::vector<json5::Value> paths, files;
                if (args.find("id")) {
                    const auto key = path_key(args);
                    if (!key) return reply(mcp::text_result("no train path of that id", true));
                    paths.push_back(describe(*key, true));
                } else {
                    auto* s = objects_.track_scene();
                    for (const auto* object : s ? s->ordered() : std::vector<scene::Object*>{})
                        if (track::is_train_path_object(*object)) paths.push_back(describe({SceneKey::track_scene(), object->id()}, false));
                }
                for (const auto& file : own_files()) files.push_back(mcp::string_value(file + ".pat"));
                reply(result(mcp::object_value({{"paths", mcp::array_value(std::move(paths))}, {"files", mcp::array_value(std::move(files))}})));
            },
    });
    endpoint.add_tool({
        .name = "train_path_draw",
        .title = "Draw a train path",
        .description = "A train path made (one step of the undo): from the track nearest `start` to the track nearest `end`, through the points of "
                       "`through`; the way between them is found on the track as the build would build it (the shortest, straight through switches "
                       "rather than off them), with a turn back put in where the train has to run past a switch and return. No way: the error says "
                       "where it breaks, nothing made. Names not given are the stations' and sidings' by its ends. Answers the path (train_paths). "
                       "Deleted as any object (objects_edit).",
        .input_schema = object_schema({{"start", place_schema},
                                       {"end", place_schema},
                                       {"through", through_schema},
                                       {"name", typed_schema("string", "Its name.")},
                                       {"start_name", typed_schema("string", "The start in words.")},
                                       {"end_name", typed_schema("string", "The end in words.")},
                                       {"reach", typed_schema("number", "The track found within these metres (25 default).")}},
                                      {"start", "end"}),
        .changes = true,
        .call =
            [this, off, point_from, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                const double reach = std::clamp(number_of(args.find("reach"), 25.0), 0.1, 1000.0);
                std::vector<TrainPathPoint> points;
                std::string error;
                std::vector<const json5::Value*> given{args.find("start")};
                if (const auto* through = args.find("through"); through && through->is_array())
                    for (const auto& p : through->items) given.push_back(&p);
                given.push_back(args.find("end"));
                for (const auto* p : given) {
                    if (!p || !p->is_object()) return reply(mcp::text_result("start and end: {tile_x, tile_z, x, z} needed", true));
                    const auto point = point_from(*p, reach, error);
                    if (!point) return reply(mcp::text_result(error, true));
                    points.push_back(*point);
                }
                points.front().kind = points.back().kind = TrainPathPointKind::through;
                const auto key = draw(std::move(points), {string_of(args.find("name")), string_of(args.find("start_name")), string_of(args.find("end_name"))},
                                      tr("Draw a train path"), error);
                if (!key) return reply(mcp::text_result(error, true));
                reply(result(describe(*key, true)));
            },
    });
    endpoint.add_tool({
        .name = "train_path_edit",
        .title = "Change a train path",
        .description = "A train path's names, file or points changed (one step each of the undo): name, start_name, end_name; file: its name in PATHS "
                       "without .pat; start, end: moved to the track nearest these places; through: the points between them, all of them again "
                       "(an empty list: none). A change that leaves it no way is refused with where it breaks. Answers the path.",
        .input_schema = object_schema({{"id", id_schema},
                                       {"name", typed_schema("string", "Its name.")},
                                       {"start_name", typed_schema("string", "The start in words.")},
                                       {"end_name", typed_schema("string", "The end in words.")},
                                       {"file", typed_schema("string", "Its file in PATHS, without .pat.")},
                                       {"start", place_schema},
                                       {"end", place_schema},
                                       {"through", through_schema},
                                       {"reach", typed_schema("number", "The track found within these metres (25 default).")}},
                                      {"id"}),
        .changes = true,
        .call =
            [this, off, path_key, point_from, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                const auto key = path_key(args);
                if (!key) return reply(mcp::text_result("no train path of that id", true));
                const auto* object = objects_.frame_.world->find(*key);
                const auto* path = object->get<track::TrackTrainPath>();
                const double reach = std::clamp(number_of(args.find("reach"), 25.0), 0.1, 1000.0);
                std::string error;
                auto points = path->points;
                for (const char* which : {"start", "end"}) {
                    const auto* p = args.find(which);
                    if (!p || !p->is_object()) continue;
                    auto point = point_from(*p, reach, error);
                    if (!point) return reply(mcp::text_result(error, true));
                    point->kind = TrainPathPointKind::through;
                    if (points.size() < 2) return reply(mcp::text_result("the path has no start or no end: draw it again", true));
                    (which[0] == 's' ? points.front() : points.back()) = *point;
                }
                if (const auto* through = args.find("through"); through && through->is_array()) {
                    std::vector<TrainPathPoint> again{points.front()};
                    for (const auto& p : through->items) {
                        const auto point = point_from(p, reach, error);
                        if (!point) return reply(mcp::text_result(error, true));
                        again.push_back(*point);
                    }
                    again.push_back(points.back());
                    points = std::move(again);
                }
                const TrainPathWords was{object->name, path->start_name, path->end_name};
                const TrainPathWords words{string_of(args.find("name"), was.name), string_of(args.find("start_name"), was.start),
                                           string_of(args.find("end_name"), was.end)};
                if (points != path->points) error = set_points(*key, std::move(points), tr("Change a train path's point"));
                if (error.empty() && words != was) error = set_words(*key, words, tr("Change a train path's names"));
                if (const auto* file = args.find("file"); error.empty() && file && file->is_string()) error = set_file(*key, file->string, tr("Change a train path's file"));
                if (!error.empty()) return reply(mcp::text_result(error, true));
                reply(result(describe(*key, true)));
            },
    });
    endpoint.add_tool({
        .name = "train_path_reverse",
        .title = "The way back",
        .description = "A train path turned round (one step of the undo): the way back over the same rails, its start and end exchanged with their "
                       "names. beside: the path stays and the way back is a path of its own (`name` its name). Answers the path.",
        .input_schema = object_schema({{"id", id_schema},
                                       {"beside", typed_schema("boolean", "The way back made beside the path (false default: in its place).")},
                                       {"name", typed_schema("string", "The new path's name (beside).")}},
                                      {"id"}),
        .changes = true,
        .call =
            [this, off, path_key, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                auto key = path_key(args);
                if (!key) return reply(mcp::text_result("no train path of that id", true));
                std::string error;
                if (bool_of(args.find("beside"), false)) key = way_back(*key, string_of(args.find("name")), error);
                else error = turn_round(*key, tr("Turn a train path round"));
                if (!error.empty() || !key) return reply(mcp::text_result(error, true));
                reply(result(describe(*key, true)));
            },
    });
}

} // namespace openrts::editor
