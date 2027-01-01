// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "track_parts.hpp"

#include "track_object_common.hpp"

#include <openrts/core/json5.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/network.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <utility>

namespace openrts::editor {

namespace json5 = core::json5;
namespace look = ui::look;
using objects_common::bool_of;
using objects_common::label_at;
using objects_common::number_of;
using objects_common::picture_of;
using track::CurvePartKind;
using ui::tr;
using ui::trf;

namespace {

constexpr ImU32 colour_part = IM_COL32(255, 205, 90, 255);
constexpr ImU32 colour_tick = IM_COL32(255, 255, 255, 190);

[[nodiscard]] ObjectKey key_of(const scene::ObjectId id) { return {SceneKey::track_scene(), id}; }

[[nodiscard]] const char* kind_name(const CurvePartKind kind) {
    switch (kind) {
    case CurvePartKind::transition: return tr("Transition curve");
    case CurvePartKind::arc: return tr("Arc");
    default: return tr("Straight track");
    }
}
[[nodiscard]] const char* kind_id(const CurvePartKind kind) {
    switch (kind) {
    case CurvePartKind::transition: return "transition";
    case CurvePartKind::arc: return "arc";
    default: return "straight";
    }
}

[[nodiscard]] std::string problem_words(const track::PartEditProblem problem) {
    using P = track::PartEditProblem;
    switch (problem) {
    case P::none: return {};
    case P::not_there: return tr("The track has no such part.");
    case P::inner_straight: return tr("This straight lies between two curves: its length follows from them.");
    case P::held: return tr("This straight's end is joined: its length follows from the track there.");
    case P::no_straight: return tr("The curve's end is joined and there is no straight beside it to give way.");
    case P::too_short: return tr("A part of the curve would be gone.");
    case P::no_room: return tr("The straights beside the curve are too short for it.");
    case P::transitions: return tr("The transitions are too long for this curve.");
    case P::wide_arc: return tr("This arc turns more than one corner can: change it in its points.");
    }
    return {};
}

// A laid line's place at `s`.
[[nodiscard]] glm::dvec3 line_point(const track::LaidLine& line, const track::Profile& heights, const double s) {
    const auto it = std::upper_bound(line.pieces.begin(), line.pieces.end(), s, [](const double at, const auto& piece) { return at < piece.s; });
    const auto& piece = it == line.pieces.begin() ? line.pieces.front() : *(it - 1);
    const auto pose = track::advance(piece.start, piece.element, std::clamp(s - piece.s, 0.0, piece.element.length));
    return {pose.position.x, heights.height(s), pose.position.y};
}

[[nodiscard]] std::vector<glm::dvec3> line_points(const track::LaidLine& line, const double from, const double to) {
    const track::Profile heights(line.heights);
    const int steps = std::clamp(static_cast<int>(std::ceil((to - from) / 2.0)), 1, 400);
    std::vector<glm::dvec3> out;
    out.reserve(static_cast<std::size_t>(steps) + 1);
    for (int i = 0; i <= steps; ++i) out.push_back(line_point(line, heights, from + (to - from) * i / steps));
    return out;
}

// Nothing of it is otherwise.
[[nodiscard]] bool same_line(const track::LaidLine& a, const track::LaidLine& b) {
    if (a.pieces.size() != b.pieces.size() || a.heights.size() != b.heights.size()) return false;
    for (std::size_t i = 0; i < a.pieces.size(); ++i) {
        const auto& p = a.pieces[i];
        const auto& q = b.pieces[i];
        if (p.element.kind != q.element.kind || std::abs(p.element.length - q.element.length) > 1e-7 || glm::length(p.start.position - q.start.position) > 1e-7
            || std::abs(p.element.curvature_start - q.element.curvature_start) > 1e-12 || std::abs(p.element.curvature_end - q.element.curvature_end) > 1e-12
            || std::abs(p.cant_start - q.cant_start) > 1e-6 || std::abs(p.cant_end - q.cant_end) > 1e-6)
            return false;
    }
    for (std::size_t i = 0; i < a.heights.size(); ++i)
        if (std::abs(a.heights[i].chainage - b.heights[i].chainage) > 1e-7 || std::abs(a.heights[i].height - b.heights[i].height) > 1e-7
            || std::abs(a.heights[i].radius - b.heights[i].radius) > 1e-4 * (std::max)(1.0, a.heights[i].radius))
            return false;
    return true;
}

// An alignment's object as `data` has it.
void write(scene::Object& object, track::TrackAlignment& alignment, const track::AlignmentData& data) {
    object.transform().position = data.origin;
    object.transform().rotation = glm::identity<glm::quat>();
    alignment.points = data.points;
    alignment.profile = data.profile;
}

// What stands on the track where `moved` says, in the open step.
void carry(World& world, const track::CarryTrackSpot& moved) {
    auto* scene = world.scene(SceneKey::track_scene());
    if (!scene) return;
    std::vector<ObjectKey> carried;
    track::carry_on_track(*scene, moved, [&](scene::Object& object) {
        world.touch(key_of(object.id()));
        carried.push_back(key_of(object.id()));
    });
    for (const auto& key : carried) world.carried(key);
}

} // namespace

void carry_to(World& world, const ObjectKey& from, const std::span<const ObjectKey> to) {
    const auto* object = world.find(from);
    if (!object) return;
    track::TrackPathIndex index;
    const auto& pieces = world.track_pieces();
    const auto add = [&](const scene::Object& o) {
        for (std::uint32_t p = 0; p < track::track_path_count(o, pieces); ++p)
            if (auto line = track::track_path(o, p, pieces); line && line->pose) {
                const auto start = line->pose(0.0).position;
                index.entries.push_back({o.id(), p, std::move(*line), start});
            }
    };
    for (const auto& key : to)
        if (const auto* o = world.find(key)) add(*o);
    std::map<std::uint32_t, std::optional<track::TrackPathLine>> lines;
    carry(world, [&](const track::TrackSpot& spot) -> std::optional<track::CarriedSpot> {
        if (spot.track != from.id) return std::nullopt;
        const auto [it, first] = lines.try_emplace(spot.path);
        if (first) it->second = track::track_path(*object, spot.path, pieces);
        if (!it->second || !it->second->pose) return std::nullopt;
        const auto was = it->second->pose(std::clamp(spot.distance, 0.0, it->second->length));
        const auto found = track::nearest_track_place(index, was.position, 1.0);
        if (!found) return std::nullopt;
        return track::CarriedSpot{{found->track, found->path, found->distance}, std::cos(found->pose.heading - was.heading) < 0.0};
    });
}

namespace {

[[nodiscard]] const track::TrackAlignment* alignment_of(World& world, const ObjectKey& key) {
    const auto* object = key.scene.track ? world.find(key) : nullptr;
    return object && !object->parent() && !object->get<track::TrackBundle>() ? object->get<track::TrackAlignment>() : nullptr;
}

} // namespace

std::size_t CurveParts::object_of(const std::size_t part) const {
    if (part >= parts.size() || laid.objects.empty()) return 0;
    const double middle = 0.5 * (parts[part].from + parts[part].to);
    std::size_t i = 0;
    while (i + 1 < laid.objects.size() && middle > laid.objects[i].to) ++i;
    return i;
}

std::optional<CurveParts> curve_parts(World& world, const ObjectKey& key) {
    if (!alignment_of(world, key)) return std::nullopt;
    const auto* scene = world.scene(SceneKey::track_scene());
    auto laid = scene ? track::curve_objects(*scene, key.id) : std::nullopt;
    if (!laid) return std::nullopt;
    CurveParts out;
    if (laid->objects.size() > 1) {
        if (auto data = track::as_alignment(laid->line, 0, laid->line.pieces.size() - 1)) {
            out.points = std::move(data->points);
            out.profile = std::move(data->profile);
            out.origin = data->origin;
        } else {
            const scene::ObjectId alone[]{key.id};
            laid = track::objects_line(*scene, alone);
            if (!laid) return std::nullopt;
        }
    }
    if (laid->objects.size() == 1) {
        const auto* alignment = alignment_of(world, key);
        out.points = alignment->points;
        out.profile = alignment->profile;
    }
    out.laid = std::move(*laid);
    for (const auto& object : out.laid.objects) out.objects.push_back(key_of(object.object));
    out.parts = track::alignment_parts(track::plan_alignment(out.points));
    if (out.parts.empty()) return std::nullopt;
    const auto free_at = [&](const track::LineObject& object, const bool start) {
        const auto* alignment = alignment_of(world, key_of(object.object));
        return alignment && !((start != object.against) ? alignment->start : alignment->end).joined();
    };
    out.free = {free_at(out.laid.objects.front(), true), free_at(out.laid.objects.back(), false)};
    return out;
}

PartsMade take_apart(World& world, const ObjectKey& key) {
    PartsMade out;
    const auto fail = [&](const char* const why) {
        out.error = why;
        return out;
    };
    const auto* alignment = alignment_of(world, key);
    if (!alignment) return fail(tr("Only a drawn track is taken apart."));
    const auto line = track::laid_line(*alignment, world.find(key)->transform());
    if (!line) return fail(tr("The track has mistakes: the Problems window tells them."));
    const auto parts = track::alignment_parts(track::plan_alignment(alignment->points));
    if (parts.size() < 2) return fail(tr("It is one part already."));
    std::vector<track::AlignmentData> made;
    for (const auto& part : parts) {
        auto data = track::as_alignment(*line, part.first, part.last);
        if (!data) return fail(tr("This track cannot be taken apart."));
        made.push_back(std::move(*data));
    }
    world.touch(key);
    const auto name = World::own_name(*world.find(key));
    const auto use = alignment->use;
    const auto after = alignment->end;
    out.objects.push_back(key);
    for (std::size_t i = 1; i < parts.size(); ++i) {
        const auto next = world.make_object(key.scene, name.empty() ? std::string()
                                                                    : name + ": "
                                                                          + (parts[i].kind == CurvePartKind::arc          ? tr("arc")
                                                                             : parts[i].kind == CurvePartKind::transition ? tr("transition curve")
                                                                                                                           : tr("straight")));
        if (!next) return fail(tr("This track cannot be taken apart."));
        auto* object = world.find(*next);
        auto& own = object->add<track::TrackAlignment>();
        own.use = use;
        write(*object, own, made[i]);
        out.objects.push_back(*next);
    }
    {
        auto* object = world.find(key);
        write(*object, *object->get<track::TrackAlignment>(), made[0]);
    }
    // Joined one to the next, the last to what the track ran on into.
    for (std::size_t i = 0; i + 1 < out.objects.size(); ++i) track::join(*world.find(out.objects[i]), 1, *world.find(out.objects[i + 1]), 0);
    if (after.joined()) {
        const auto neighbour = key_of(after.object.id);
        if (world.find(neighbour)) {
            world.touch(neighbour);
            track::join(*world.find(out.objects.back()), 1, *world.find(neighbour), after.connector);
        }
    }
    const auto part_at = [&](const double distance) {
        std::size_t i = 0;
        while (i + 1 < parts.size() && distance > parts[i].to + 1e-9) ++i;
        return i;
    };
    // (A signal whose head is on the next part: it stops at its own part's end.)
    if (const auto* scene = world.scene(key.scene))
        for (const auto* object : scene->ordered()) {
            const auto* a = object->get<track::TrackAttachment>();
            const auto* signal = object->get<track::TrackSignal>();
            if (!a || !signal || a->track.id != key.id) continue;
            const auto& part = parts[part_at(a->distance)];
            if (std::any_of(signal->heads.begin(), signal->heads.end(), [&](const auto& head) {
                    return !head.kept && (a->distance + head.offset < part.from - 1e-3 || a->distance + head.offset > part.to + 1e-3);
                }))
                ++out.heads;
        }
    carry(world, [&](const track::TrackSpot& spot) -> std::optional<track::CarriedSpot> {
        if (spot.track != key.id) return std::nullopt;
        const auto i = part_at(spot.distance);
        if (i == 0) return std::nullopt;
        return track::CarriedSpot{{out.objects[i].id, spot.path, std::clamp(spot.distance - parts[i].from, 0.0, parts[i].length())}, false};
    });
    world.changed(key.scene);
    return out;
}

PartsMade put_together(World& world, const std::span<const ObjectKey> keys) {
    PartsMade out;
    const auto fail = [&](const char* const why) {
        out.error = why;
        return out;
    };
    std::vector<scene::ObjectId> ids;
    for (const auto& key : keys) {
        if (!alignment_of(world, key)) return fail(tr("Choose drawn tracks joined one after another."));
        ids.push_back(key.id);
    }
    if (ids.size() < 2) return fail(tr("Choose drawn tracks joined one after another."));
    const auto track_key = SceneKey::track_scene();
    const auto line = track::objects_line(*world.scene(track_key), ids);
    if (!line) return fail(tr("The chosen tracks are not joined one after another, or one has mistakes."));
    const auto whole = track::as_alignment(line->line, 0, line->line.pieces.size() - 1);
    if (!whole) return fail(tr("They do not make one track: a transition between two arcs."));
    for (std::size_t i = 1; i < line->objects.size(); ++i)
        if (!world.find(key_of(line->objects[i].object))->children().empty()) return fail(tr("Objects are put under one of them in the list: take them out first."));
    const auto joint_at = [&](const track::LineObject& object, const bool start) {
        const auto* alignment = alignment_of(world, key_of(object.object));
        return (start != object.against) ? alignment->start : alignment->end;
    };
    const auto before = joint_at(line->objects.front(), true), after = joint_at(line->objects.back(), false);
    for (const auto& object : line->objects) world.touch(key_of(object.object));
    const auto kept = key_of(line->objects.front().object);
    carry(world, [&](const track::TrackSpot& spot) -> std::optional<track::CarriedSpot> {
        for (const auto& object : line->objects) {
            if (object.object != spot.track) continue;
            if (object.object == kept.id && !object.against) return std::nullopt;
            const double s = object.against ? object.to - spot.distance : object.from + spot.distance;
            return track::CarriedSpot{{kept.id, spot.path, std::clamp(s, 0.0, line->line.length)}, object.against};
        }
        return std::nullopt;
    });
    {
        auto* object = world.find(kept);
        auto& alignment = *object->get<track::TrackAlignment>();
        write(*object, alignment, *whole);
        alignment.start = {};
        alignment.end = {};
    }
    for (const auto& [joint, end] : {std::pair{before, 0u}, std::pair{after, 1u}}) {
        const auto neighbour = key_of(joint.object.id);
        if (!joint.joined() || !world.find(neighbour)) continue;
        world.touch(neighbour);
        track::join(*world.find(kept), end, *world.find(neighbour), joint.connector);
    }
    for (std::size_t i = 1; i < line->objects.size(); ++i) world.drop(key_of(line->objects[i].object));
    world.changed(track_key);
    out.objects.push_back(kept);
    return out;
}

std::string edit_curve_part(World& world, const CurveParts& curve, const std::size_t part, const track::PartEdit& edit) {
    const auto made = track::edit_part(curve.points, curve.profile, part, edit, curve.free);
    if (!made.ok()) return problem_words(made.problem);
    const auto track_key = SceneKey::track_scene();
    struct Now {
        double from = 0.0, to = 0.0;
        std::optional<track::AlignmentData> data; // none: as it was
    };
    std::vector<Now> now(curve.laid.objects.size());
    if (curve.objects.size() == 1) {
        const auto* object = world.find(curve.objects.front());
        if (!object || !object->get<track::TrackAlignment>()) return problem_words(track::PartEditProblem::not_there);
        world.touch(curve.objects.front());
        auto& alignment = *world.find(curve.objects.front())->get<track::TrackAlignment>();
        alignment.points = made.points;
        alignment.profile = made.profile;
        now.front().to = track::plan_alignment(made.points).length;
    } else {
        track::TrackAlignment whole;
        whole.points = made.points;
        whole.profile = made.profile;
        scene::Scene scratch;
        auto& at = scratch.create("");
        at.transform().position = curve.origin;
        const auto line = track::laid_line(whole, at.transform());
        if (!line) return problem_words(track::PartEditProblem::no_room);
        for (std::size_t i = 0; i < now.size(); ++i) {
            const auto& object = curve.laid.objects[i];
            now[i].from = i == 0 ? 0.0 : now[i - 1].to;
            now[i].to = i + 1 == now.size() ? line->length : made.moved(object.to);
            auto own = track::cut_line(*line, now[i].from, now[i].to);
            if (same_line(own, track::cut_line(curve.laid.line, object.from, object.to))) continue;
            if (object.against) own = track::turned_round(own);
            now[i].data = own.pieces.empty() ? std::nullopt : track::as_alignment(own, 0, own.pieces.size() - 1);
            if (!now[i].data) return problem_words(track::PartEditProblem::too_short);
        }
        for (std::size_t i = 0; i < now.size(); ++i) {
            if (!now[i].data) continue;
            world.touch(curve.objects[i]);
            auto* object = world.find(curve.objects[i]);
            write(*object, *object->get<track::TrackAlignment>(), *now[i].data);
        }
    }
    // What stands on a straight stays there, on a curve keeps its share of it.
    carry(world, [&](const track::TrackSpot& spot) -> std::optional<track::CarriedSpot> {
        for (std::size_t i = 0; i < now.size(); ++i) {
            const auto& object = curve.laid.objects[i];
            if (object.object != spot.track) continue;
            const double s = made.moved(object.against ? object.to - spot.distance : object.from + spot.distance);
            const double distance = std::clamp(object.against ? now[i].to - s : s - now[i].from, 0.0, now[i].to - now[i].from);
            if (std::abs(distance - spot.distance) < 1e-7) return std::nullopt;
            return track::CarriedSpot{{spot.track, spot.path, distance}, false};
        }
        return std::nullopt;
    });
    world.changed(track_key);
    return {};
}

// ---- The window's -----------------------------------------------------------

void TrackParts::update(const TrackPartsFrame& frame) {
    frame_ = frame;
    refresh();
}

std::vector<ObjectKey> TrackParts::chosen_tracks() const {
    std::vector<ObjectKey> out;
    if (!frame_.world || !frame_.world->active()) return out;
    for (const auto& key : frame_.world->choice()) {
        if (!alignment_of(*frame_.world, key)) return {};
        out.push_back(key);
    }
    return out;
}

std::optional<ObjectKey> TrackParts::chosen_track() const {
    const auto keys = chosen_tracks();
    return keys.size() == 1 ? std::optional(keys.front()) : std::nullopt;
}

void TrackParts::refresh() {
    const auto key = chosen_track();
    const auto revision = frame_.world && frame_.world->active() ? frame_.world->track_revision() : 0;
    if (key == key_ && revision == seen_) return;
    const bool another = key != key_;
    // Another object of the curve shown: its own part.
    const bool of_shown = another && key && curve_ && std::find(curve_->objects.begin(), curve_->objects.end(), *key) != curve_->objects.end();
    const auto was = part_;
    key_ = key;
    seen_ = revision;
    curve_ = key ? curve_parts(*frame_.world, *key) : std::nullopt;
    typed_of_.reset();
    if (another) {
        part_.reset();
        note_.clear();
    }
    if (!curve_) {
        part_.reset();
        return;
    }
    if (part_ && *part_ >= curve_->parts.size()) part_.reset();
    if (another && curve_->objects.size() > 1) {
        const auto own = [&](const std::size_t part) { return curve_->objects[curve_->object_of(part)] == *key; };
        if (of_shown && was && *was < curve_->parts.size() && own(*was)) part_ = was;
        for (std::size_t i = 0; i < curve_->parts.size() && !part_; ++i)
            if (own(i)) part_ = i;
    }
}

void TrackParts::choose_part(const std::optional<std::size_t> part) {
    refresh();
    part_ = curve_ && part && *part < curve_->parts.size() ? part : std::nullopt;
    typed_of_.reset();
}

void TrackParts::choose_with_object(const std::size_t part) {
    choose_part(part);
    if (!curve_ || curve_->objects.size() < 2) return;
    const auto key = curve_->objects[curve_->object_of(part)];
    if (key_ != key) frame_.world->choose(std::span(&key, 1));
}

void TrackParts::told(const std::string& error, const std::string& done) {
    bad_ = !error.empty();
    note_ = bad_ ? error : done;
}

std::string TrackParts::split(const ObjectKey& key, const std::string& name, PartsMade* const made) {
    auto* world = frame_.world;
    if (!world || !world->active()) return tr("the live world is off: open the project whose built route the game shows");
    if (world->stepping()) return tr("a gesture is under way in the editor: try again");
    refresh();
    const auto part = key_ == key && curve_ && curve_->objects.size() == 1 ? part_ : std::nullopt;
    auto parts = take_apart(*world, key);
    if (!parts.error.empty()) {
        if (world->stepping()) world->cancel();
        return parts.error;
    }
    world->commit(name);
    const auto chosen = parts.objects[part && *part < parts.objects.size() ? *part : 0];
    world->choose(std::span(&chosen, 1));
    if (made) *made = std::move(parts);
    return {};
}

std::string TrackParts::join(const std::span<const ObjectKey> keys, const std::string& name, PartsMade* const made) {
    auto* world = frame_.world;
    if (!world || !world->active()) return tr("the live world is off: open the project whose built route the game shows");
    if (world->stepping()) return tr("a gesture is under way in the editor: try again");
    const std::vector<ObjectKey> held(keys.begin(), keys.end());
    auto parts = put_together(*world, held);
    if (!parts.error.empty()) {
        if (world->stepping()) world->cancel();
        return parts.error;
    }
    world->commit(name);
    const auto kept = parts.objects.front();
    world->choose(std::span(&kept, 1));
    if (made) *made = std::move(parts);
    return {};
}

std::string TrackParts::edit(const ObjectKey& key, const std::size_t part, const track::PartEdit& edit, const std::string& name) {
    auto* world = frame_.world;
    if (!world || !world->active()) return tr("the live world is off: open the project whose built route the game shows");
    if (world->stepping()) return tr("a gesture is under way in the editor: try again");
    const auto curve = curve_parts(*world, key);
    if (!curve) return problem_words(track::PartEditProblem::not_there);
    const auto error = edit_curve_part(*world, *curve, part, edit);
    if (!error.empty()) {
        if (world->stepping()) world->cancel();
        return error;
    }
    world->commit(name);
    return {};
}

bool TrackParts::has_ui() {
    refresh();
    return curve_.has_value() || chosen_tracks().size() > 1;
}

// The curve drawn as a plan's strip: the straights on the middle line, the
// curves up when to the right, down when to the left, the transitions
// rising to them. A click chooses.
void TrackParts::strip() {
    const auto& parts = curve_->parts;
    const float width = (std::max)(ImGui::GetContentRegionAvail().x, 1.0f), height = look::px(58.0f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##strip", {width, height});
    const bool hovered = ImGui::IsItemHovered(), clicked = ImGui::IsItemClicked();
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(at, {at.x + width, at.y + height}, look::u32(look::colour::base), look::px(4.0f));
    const float pad = look::px(8.0f), room = (std::max)(width - pad * 2.0f, 1.0f);
    // Each as long as it is, a short one still wide enough to click.
    const float least = (std::min)(look::px(10.0f), room / static_cast<float>(parts.size()));
    double total = 0.0, sharpest = 0.0;
    for (const auto& part : parts) {
        total += part.length();
        if (part.radius > 0.0) sharpest = (std::max)(sharpest, 1.0 / part.radius);
    }
    std::vector<float> wide(parts.size(), least);
    float spare = room - least * static_cast<float>(parts.size());
    if (total > 0.0 && spare > 0.0)
        for (std::size_t i = 0; i < parts.size(); ++i) wide[i] += spare * static_cast<float>(parts[i].length() / total);
    const float middle = at.y + height * 0.5f, tall = height * 0.5f - look::px(9.0f);
    const auto level = [&](const track::CurvePart& part) {
        const double share = part.radius > 0.0 && sharpest > 0.0 ? 0.4 + 0.6 * (1.0 / part.radius) / sharpest : 0.0;
        return middle - static_cast<float>(part.side * share) * tall;
    };
    float x = at.x + pad;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& part = parts[i];
        const float x1 = x + wide[i];
        const bool over = hovered && ImGui::GetIO().MousePos.x >= x && ImGui::GetIO().MousePos.x < x1;
        const bool on = part_ == i;
        const float y0 = part.kind == CurvePartKind::transition && part.into ? middle : level(part);
        const float y1 = part.kind == CurvePartKind::transition && !part.into ? middle : level(part);
        if (on || over)
            list->AddRectFilled({x, at.y + look::px(2.0f)}, {x1, at.y + height - look::px(2.0f)}, look::u32(look::colour::accent, on ? 0.30f : 0.14f), look::px(2.0f));
        if (part.kind != CurvePartKind::straight) {
            const ImVec2 body[]{{x, middle}, {x, y0}, {x1, y1}, {x1, middle}};
            list->AddConvexPolyFilled(body, 4, look::u32(look::colour::accent_text, on ? 0.45f : 0.22f));
        }
        list->AddLine({x, y0}, {x1, y1}, on ? colour_part : look::u32(part.kind == CurvePartKind::straight ? look::colour::text_dim : look::colour::accent_text),
                      look::px(on ? 3.0f : 2.0f));
        if (part.kind == CurvePartKind::arc) {
            const look::FontScope caption(look::Font::caption);
            char text[32];
            std::snprintf(text, sizeof text, "R%.0f", part.radius);
            const ImVec2 size = ImGui::CalcTextSize(text);
            if (size.x + look::px(4.0f) < wide[i])
                list->AddText({(x + x1 - size.x) * 0.5f, part.side > 0 ? middle + look::px(3.0f) : middle - size.y - look::px(3.0f)},
                              look::u32(look::colour::text), text);
        }
        if (over && clicked) choose_with_object(i);
        x = x1;
        if (!curve_ || curve_->parts.size() != parts.size()) return;
    }
}

void TrackParts::rows() {
    const auto parts = curve_->parts;
    const float row = ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().CellPadding.y * 2.0f;
    const std::size_t most = 9;
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | (parts.size() > most ? ImGuiTableFlags_ScrollY : 0);
    if (!ImGui::BeginTable("##parts", 3, flags, {0.0f, parts.size() > most ? row * static_cast<float>(most) : 0.0f})) return;
    ImGui::TableSetupColumn("##kind", ImGuiTableColumnFlags_WidthStretch, 1.3f);
    ImGui::TableSetupColumn("##radius", ImGuiTableColumnFlags_WidthStretch, 1.3f);
    ImGui::TableSetupColumn("##length", ImGuiTableColumnFlags_WidthStretch, 0.8f);
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& part = parts[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (ImGui::Selectable(kind_name(part.kind), part_ == i, ImGuiSelectableFlags_SpanAllColumns)) choose_with_object(i);
        ImGui::TableNextColumn();
        if (part.kind == CurvePartKind::arc) ImGui::TextUnformatted((part.side > 0 ? trf("R %.0f, right", part.radius) : trf("R %.0f, left", part.radius)).c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(trf("%.1f m", part.length()).c_str());
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void TrackParts::fields() {
    if (!part_ || !curve_ || *part_ >= curve_->parts.size()) return;
    const auto index = *part_;
    const auto part = curve_->parts[index];
    if (typed_of_ != index) {
        typed_of_ = index;
        length_ = part.length();
        radius_ = part.radius;
        cant_ = part.cant;
    }
    std::optional<track::PartEdit> edit;
    const auto row = [&](const char* label, const char* id, double& value, const double was, const double step, const double fast, const char* format,
                         std::optional<double> track::PartEdit::* const member, const bool open) {
        look::form_row(label);
        ImGui::BeginDisabled(!open);
        ImGui::InputDouble(id, &value, step, fast, format);
        if (ImGui::IsItemDeactivatedAfterEdit() && std::abs(value - was) > 1e-9) {
            track::PartEdit made;
            made.*member = value;
            edit = made;
        }
        ImGui::EndDisabled();
    };
    if (!look::begin_form("##part")) return;
    const bool straight = part.kind == CurvePartKind::straight, arc = part.kind == CurvePartKind::arc;
    const bool first = index == 0, last = index + 1 == curve_->parts.size();
    if (arc) row(tr("Radius, m"), "##radius", radius_, part.radius, 10.0, 100.0, "%.1f", &track::PartEdit::radius, true);
    if (arc) row(tr("Cant, mm"), "##cant", cant_, part.cant, 5.0, 20.0, "%.0f", &track::PartEdit::cant, true);
    // (An arc's length is its own only where nothing holds its end.)
    const bool open_end = (first && curve_->free.start) || (last && curve_->free.end);
    row(tr("Length, m"), "##length", length_, part.length(), 1.0, 10.0, "%.2f", &track::PartEdit::length, part.kind == CurvePartKind::transition || open_end);
    look::end_form();
    if (straight && !open_end) look::hint(first || last ? tr("Its end is joined.") : tr("Between two curves."));
    if (edit) {
        const auto key = *key_;
        told(this->edit(key, index, *edit, tr("Change a part of a curve")), {});
        typed_of_.reset();
    }
}

void TrackParts::ui() {
    if (!has_ui()) return;
    ImGui::PushID("track_parts");
    const auto several = chosen_tracks();
    if (several.size() > 1) {
        if (look::button(look::Icon::none, tr("Join into one track"), {.primary = true})) told(join(several, tr("Join into one track")), tr("Joined into one track."));
    } else if (curve_) {
        strip();
        if (curve_) rows();
        fields();
        if (curve_ && key_) {
            if (curve_->objects.size() > 1) {
                const auto label = tr("Join the curve into one track");
                if (look::button(look::Icon::none, label)) told(join(std::vector(curve_->objects), tr("Join into one track")), tr("Joined into one track."));
            } else if (curve_->parts.size() > 1 && look::button(look::Icon::none, tr("Take apart: a track for each"))) {
                PartsMade made;
                const auto error = split(*key_, tr("Take a track apart"), &made);
                told(error, made.heads > 0 ? trf("Tracks made: %zu. Signals at the cuts to look at: %zu.", made.objects.size(), made.heads)
                                            : trf("Tracks made: %zu.", made.objects.size()));
            }
            if (key_ && beside && look::button(look::Icon::none, tr("A track beside it"))) beside(*key_);
        }
    }
    if (!note_.empty()) {
        if (bad_) look::note(look::Icon::warning, note_.c_str());
        else look::hint(note_.c_str());
    }
    ImGui::PopID();
}

// ---- The picture's -------------------------------------------------------------

void TrackParts::draw_in_picture(const ImVec2 pos, const ImVec2 size) {
    picture_pos_ = pos;
    picture_size_ = size;
    if (frame_.tab != Tab::edit || !frame_.frame || !frame_.frame->edit_camera.valid || !curve_) return;
    if (frame_.tool != Tool::select && frame_.tool != Tool::move && frame_.tool != Tool::rotate && frame_.tool != Tool::track) return;
    const auto picture = picture_of(frame_.frame->edit_camera, pos, size);
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
    const auto& line = curve_->laid.line;
    const track::Profile heights(line.heights);
    // Where the parts meet.
    const auto tick = [&](const double s, const ImU32 colour, const float thick) {
        const double reach = 0.5;
        const auto at = line_point(line, heights, s);
        const auto a = line_point(line, heights, (std::max)(0.0, s - reach)), b = line_point(line, heights, (std::min)(line.length, s + reach));
        const auto way = glm::dvec2{b.x - a.x, b.z - a.z};
        const double length = glm::length(way);
        if (!(length > 0.0)) return;
        const glm::dvec3 aside{way.y / length * 2.2, 0.0, -way.x / length * 2.2};
        const auto p = picture.at(at + aside), q = picture.at(at - aside);
        if (p && q) list->AddLine(*p, *q, colour, thick);
    };
    for (std::size_t i = 1; i < curve_->parts.size(); ++i) tick(curve_->parts[i].from, colour_tick, look::px(1.5f));
    if (part_ && *part_ < curve_->parts.size()) {
        const auto& part = curve_->parts[*part_];
        std::optional<ImVec2> before, middle;
        const auto points = line_points(line, part.from, part.to);
        for (std::size_t i = 0; i < points.size(); ++i) {
            const auto p = picture.at(points[i]);
            if (p && before) list->AddLine(*before, *p, colour_part, look::px(4.0f));
            if (p && i >= points.size() / 2 && !middle) middle = p;
            before = p;
        }
        tick(part.from, colour_part, look::px(2.5f));
        tick(part.to, colour_part, look::px(2.5f));
        if (middle) {
            std::string text = kind_name(part.kind);
            if (part.kind == CurvePartKind::arc) text += trf(", R %.0f m", part.radius);
            text += ", " + trf("%.1f m", part.length());
            label_at(list, *middle, text);
        }
    }
    list->PopClipRect();
}

void TrackParts::clicked_again(const ObjectKey& key, const float x, const float y) {
    refresh();
    if (!curve_ || key_ != key || !frame_.frame || !frame_.frame->edit_camera.valid) return;
    const auto picture = picture_of(frame_.frame->edit_camera, picture_pos_, picture_size_);
    const ImVec2 at{picture_pos_.x + x * picture_size_.x, picture_pos_.y + y * picture_size_.y};
    float least = look::px(40.0f);
    std::optional<std::size_t> found;
    for (std::size_t i = 0; i < curve_->parts.size(); ++i)
        for (const auto& point : line_points(curve_->laid.line, curve_->parts[i].from, curve_->parts[i].to))
            if (const auto p = picture.at(point))
                if (const float d = objects_common::pixels_between(*p, at); d < least) {
                    least = d;
                    found = i;
                }
    if (found) choose_part(found);
}

// ---- MCP ---------------------------------------------------------------------------

void TrackParts::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto off = [this](const bool changes) -> std::optional<mcp::ToolResult> {
        if (!frame_.world || !frame_.world->active()) return mcp::text_result("the live world is off: open the project whose built route the game shows", true);
        if (changes && frame_.world->stepping()) return mcp::text_result("a gesture is under way in the editor: try again", true);
        return std::nullopt;
    };
    const auto key_value = [](const ObjectKey& key) {
        return mcp::object_value({{"track", mcp::boolean_value(true)}, {"id", mcp::number_value(static_cast<double>(key.id))}});
    };
    const auto parts_value = [this, key_value](const ObjectKey& key) -> std::optional<json5::Value> {
        const auto curve = curve_parts(*frame_.world, key);
        if (!curve) return std::nullopt;
        std::vector<json5::Value> parts, objects;
        for (std::size_t i = 0; i < curve->parts.size(); ++i) {
            const auto& part = curve->parts[i];
            auto value = mcp::object_value({{"part", mcp::number_value(static_cast<double>(i))},
                                            {"kind", mcp::string_value(kind_id(part.kind))},
                                            {"object", key_value(curve->objects[curve->object_of(i)])},
                                            {"from", mcp::number_value(part.from)},
                                            {"length", mcp::number_value(part.length())}});
            if (part.kind != CurvePartKind::straight) {
                mcp::set_member(value, "radius", mcp::number_value(part.radius));
                mcp::set_member(value, "turn", mcp::number_value(part.turn));
                mcp::set_member(value, "cant", mcp::number_value(part.cant));
            }
            if (part.kind == CurvePartKind::transition) mcp::set_member(value, "into", mcp::boolean_value(part.into));
            parts.push_back(std::move(value));
        }
        for (const auto& object : curve->objects) objects.push_back(key_value(object));
        return mcp::object_value({{"objects", mcp::array_value(std::move(objects))},
                                  {"length", mcp::number_value(curve->laid.line.length)},
                                  {"parts", mcp::array_value(std::move(parts))}});
    };
    const auto id_schema = typed_schema("integer", "The track scene's object: a drawn track (TrackAlignment).");
    const auto key_from = [](const json5::Value* value) { return key_of(static_cast<scene::ObjectId>(number_of(value, 0.0))); };

    endpoint.add_tool({
        .name = "track_parts",
        .title = "What a curve consists of",
        .description = "A drawn track's parts in order (docs/editor.md, \"Parts of a curve\"): straight, transition, arc, each with its "
                       "number, where it starts and its length (m), its radius, turn (degrees, to the right positive) and cant (mm), "
                       "and the object it is. A curve taken apart is told whole: the objects joined there up to the straights either "
                       "side (objects, in order). part: that one chosen, as a click on it in the window does (the object chosen too); "
                       "a snapshot shows it.",
        .input_schema = object_schema({{"id", id_schema}, {"part", typed_schema("integer", "The part to choose.")}}, {"id"}),
        .call =
            [this, off, parts_value, key_from](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off(false)) return reply(std::move(*refused));
                const auto key = key_from(args.find("id"));
                const auto value = parts_value(key);
                if (!value) return reply(mcp::text_result("no drawn track of one line without mistakes with that id", true));
                if (const auto* part = args.find("part"); part && part->is_number()) {
                    frame_.world->choose(std::span(&key, 1));
                    refresh();
                    if (part->number >= 0.0) choose_with_object(static_cast<std::size_t>(part->number));
                }
                reply(mcp::text_result(json5::write(*value, {.strict = true})));
            },
    });
    endpoint.add_tool({
        .name = "track_part_edit",
        .title = "Change a part of a curve",
        .description = "One part of a drawn track changed (track_parts numbers them), one step of the undo: a transition's `length`, an "
                       "arc's `radius` and `cant`, a straight's `length` at a free end. The straights either side stay on their lines "
                       "and give way; a curve taken apart is changed as one, each object keeps its part. A curve with nothing after "
                       "it is laid on from its other side, its arc's `length` may be given. What stands on a straight stays in its "
                       "place, on a curve it keeps its share of the part. Answers the parts as they are now.",
        .input_schema = object_schema({{"id", id_schema},
                                       {"part", typed_schema("integer", "Its number in track_parts.")},
                                       {"length", typed_schema("number", "m")},
                                       {"radius", typed_schema("number", "m")},
                                       {"cant", typed_schema("number", "mm")}},
                                      {"id", "part"}),
        .changes = true,
        .call =
            [this, off, parts_value, key_from](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off(true)) return reply(std::move(*refused));
                const auto key = key_from(args.find("id"));
                track::PartEdit edit;
                const auto number = [&](const char* name) -> std::optional<double> {
                    const auto* value = args.find(name);
                    return value && value->is_number() ? std::optional(value->number) : std::nullopt;
                };
                edit.length = number("length");
                edit.radius = number("radius");
                edit.cant = number("cant");
                const double part = number_of(args.find("part"), -1.0);
                if (part < 0.0 || (!edit.length && !edit.radius && !edit.cant)) return reply(mcp::text_result("part, and length, radius or cant", true));
                frame_.world->set_step_prefix("MCP: ");
                const auto error = this->edit(key, static_cast<std::size_t>(part), edit, tr("Change a part of a curve"));
                frame_.world->set_step_prefix({});
                if (!error.empty()) return reply(mcp::text_result(error, true));
                const auto value = parts_value(key);
                reply(mcp::text_result(value ? json5::write(*value, {.strict = true}) : std::string("{}")));
            },
    });
    endpoint.add_tool({
        .name = "track_take_apart",
        .title = "Take a track apart",
        .description = "A drawn track made an object for each of its parts (a straight, a transition, an arc), one step of the undo: "
                       "joined one to the next with the curvature, the cant and the heights as they were, the first keeping the "
                       "track's id; signals, posts, platforms, train paths and contact lines keep their places. `signals`: those with "
                       "a head past the cut they stand at (to be looked at). Answers the objects in order.",
        .input_schema = object_schema({{"id", id_schema}}, {"id"}),
        .changes = true,
        .call =
            [this, off, key_from, key_value](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off(true)) return reply(std::move(*refused));
                PartsMade made;
                frame_.world->set_step_prefix("MCP: ");
                const auto error = split(key_from(args.find("id")), tr("Take a track apart"), &made);
                frame_.world->set_step_prefix({});
                if (!error.empty()) return reply(mcp::text_result(error, true));
                std::vector<json5::Value> objects;
                for (const auto& key : made.objects) objects.push_back(key_value(key));
                reply(mcp::text_result(json5::write(mcp::object_value({{"objects", mcp::array_value(std::move(objects))},
                                                                      {"signals", mcp::number_value(static_cast<double>(made.heads))}}),
                                                    {.strict = true})));
            },
    });
    endpoint.add_tool({
        .name = "track_put_together",
        .title = "Join tracks into one",
        .description = "Drawn tracks joined one after another made one (ids, in any order; id alone: the whole curve it is a part of), one "
                       "step of the undo. The first along the line keeps its id; what stands on them keeps its place. Refused when "
                       "they are not joined in a row, or a transition runs between two arcs (no one track has that). Answers the "
                       "object.",
        .input_schema = object_schema({{"ids", typed_schema("array", "The tracks' ids.")}, {"id", id_schema}}),
        .changes = true,
        .call =
            [this, off, key_from, key_value](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off(true)) return reply(std::move(*refused));
                std::vector<ObjectKey> keys;
                if (const auto* ids = args.find("ids"); ids && ids->is_array())
                    for (const auto& id : ids->items) keys.push_back(key_from(&id));
                else if (const auto curve = curve_parts(*frame_.world, key_from(args.find("id")))) keys = curve->objects;
                PartsMade made;
                frame_.world->set_step_prefix("MCP: ");
                const auto error = join(keys, tr("Join into one track"), &made);
                frame_.world->set_step_prefix({});
                if (!error.empty()) return reply(mcp::text_result(error, true));
                reply(mcp::text_result(json5::write(mcp::object_value({{"object", key_value(made.objects.front())}}), {.strict = true})));
            },
    });
}

} // namespace openrts::editor
