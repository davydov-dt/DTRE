// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/attach.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

#include <openrts/track/bundle.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/placements.hpp>

namespace openrts::track {

namespace {

constexpr double pi = std::numbers::pi;
constexpr double degrees = pi / 180.0;

double wrap(double a) {
    while (a > pi) a -= 2.0 * pi;
    while (a <= -pi) a += 2.0 * pi;
    return a;
}

glm::dvec3 forward_of(const double heading) { return {std::sin(heading), 0.0, std::cos(heading)}; }
glm::dvec3 right_of(const double heading) { return {std::cos(heading), 0.0, -std::sin(heading)}; }

double plan_distance(const glm::dvec3& a, const glm::dvec3& b) { return std::hypot(a.x - b.x, a.z - b.z); }

} // namespace

std::shared_ptr<const scene::Transform> transform_held(const scene::Transform& t) {
    auto copy = std::make_shared<scene::Transform>();
    copy->position = t.position;
    copy->rotation = t.rotation;
    copy->scale = t.scale;
    return copy;
}

namespace {

} // namespace

std::size_t track_path_count(const scene::Object& track, const PieceSource& pieces) {
    const bool axis = track.get<TrackAlignment>() || track.get<TrackFormula>();
    if (axis && track.get<TrackBundle>()) {
        const auto shape = bundle_shape(track, pieces);
        return shape && shape->ok() ? shape->tracks() : 0;
    }
    if (axis) return 1;
    if (const auto* piece = track.get<TrackPiece>()) {
        const auto definition = pieces ? pieces(*piece) : nullptr;
        return definition ? definition->paths.size() : 0;
    }
    return 0;
}

TrackPathLine piece_path_line(const TrackPieceDefinition& piece, const std::uint32_t path, const scene::Transform& transform) {
    TrackPathLine line;
    if (path >= piece.paths.size()) return line;
    const auto& p = piece.paths[path];
    line.length = path_length(p);
    const auto rotation = glm::normalize(glm::dquat(transform.rotation));
    line.pose = [p, held = transform_held(transform), rotation, length = line.length](const double s) {
        const auto at = path_pose(p, std::clamp(s, 0.0, length));
        TrackPose out;
        out.position = piece_point(*held, {at.position.x, p.start.y, at.position.y});
        const auto d = rotation * glm::dvec3{std::sin(at.heading), 0.0, std::cos(at.heading)};
        out.heading = std::atan2(d.x, d.z);
        out.grade = d.y / (std::max)(std::hypot(d.x, d.z), 1e-9);
        out.curvature = path_curvature(p, std::clamp(s, 0.0, length));
        return out;
    };
    return line;
}

std::optional<TrackPathLine> track_path(const scene::Object& track, const std::uint32_t path, const PieceSource& pieces) {
    const bool axis = track.get<TrackAlignment>() || track.get<TrackFormula>();
    if (axis && track.get<TrackBundle>()) {
        const auto shape = bundle_shape(track, pieces);
        if (!shape || !shape->ok() || path >= shape->tracks()) return std::nullopt;
        TrackPathLine line;
        line.length = shape->length();
        line.pose = [shape, path](const double s) { return shape->sample(path, std::clamp(s, 0.0, shape->length())).pose(); };
        return line;
    }
    if (axis) {
        if (path != 0) return std::nullopt;
        auto a = bundle_axis(track);
        if (!a) return std::nullopt;
        TrackPathLine line;
        line.length = a->length;
        line.pose = [pose = std::move(a->pose), length = a->length](const double s) { return pose(std::clamp(s, 0.0, length)); };
        return line;
    }
    if (const auto* piece = track.get<TrackPiece>()) {
        const auto definition = pieces ? pieces(*piece) : nullptr;
        if (!definition || path >= definition->paths.size()) return std::nullopt;
        return piece_path_line(*definition, path, track.transform());
    }
    return std::nullopt;
}

AttachedPlace attached_place(const TrackAttachment& a, const TrackPathLine& line, const double along) {
    AttachedPlace out;
    if (!line.pose) return out;
    out.track = line.pose(a.distance + along);
    const double facing = wrap(out.track.heading + (a.reversed ? pi : 0.0));
    out.track.heading = facing;
    const double aside = a.side == TrackSide::right ? a.sideways : -a.sideways;
    out.position = out.track.position + forward_of(facing) * a.ahead + right_of(facing) * aside + glm::dvec3(0.0, a.height, 0.0);
    out.rotation = glm::angleAxis(facing + a.turn * degrees, glm::dvec3(0.0, 1.0, 0.0));
    return out;
}

std::optional<AttachedPlace> attached_place(const scene::Scene& scene, const TrackAttachment& a, const PieceSource& pieces, const double along) {
    const auto* track = scene.find(a.track.id);
    if (!track) return std::nullopt;
    const auto line = track_path(*track, a.path, pieces);
    if (!line) return std::nullopt;
    return attached_place(a, *line, along);
}

void attach_offsets(TrackAttachment& a, const TrackPose& at_path, const glm::dvec3& position, const glm::dquat& rotation) {
    const double facing = wrap(at_path.heading + (a.reversed ? pi : 0.0));
    const auto d = position - at_path.position;
    const auto fw = forward_of(facing), right = right_of(facing);
    a.ahead = d.x * fw.x + d.z * fw.z;
    const double aside = d.x * right.x + d.z * right.z;
    a.side = aside < 0.0 ? TrackSide::left : TrackSide::right;
    a.sideways = std::abs(aside);
    a.height = d.y;
    const auto v = glm::normalize(rotation) * glm::dvec3(0.0, 0.0, 1.0);
    a.turn = wrap(std::atan2(v.x, v.z) - facing) / degrees;
}

std::optional<TrackPlaceFound> nearest_on_path(const TrackPathLine& line, const glm::dvec3& position) {
    if (!line.pose || !(line.length >= 0.0)) return std::nullopt;
    const int count = (std::max)(1, static_cast<int>(std::ceil(line.length / 2.0)));
    double best_s = 0.0, best = 1e300;
    for (int i = 0; i <= count; ++i) {
        const double s = line.length * i / count;
        const double d = plan_distance(line.pose(s).position, position);
        if (d < best) {
            best = d;
            best_s = s;
        }
    }
    // Along the tangent to the foot of the perpendicular.
    double s = best_s;
    for (int k = 0; k < 6; ++k) {
        const auto p = line.pose(s);
        const auto fw = forward_of(p.heading);
        const double along = (position.x - p.position.x) * fw.x + (position.z - p.position.z) * fw.z;
        const double next = std::clamp(s + along, 0.0, line.length);
        if (std::abs(next - s) < 1e-6) {
            s = next;
            break;
        }
        s = next;
    }
    TrackPlaceFound found;
    found.distance = s;
    found.pose = line.pose(s);
    found.aside = plan_distance(found.pose.position, position);
    if (found.aside > best) { // the refinement wandered off: the sample's
        found.distance = best_s;
        found.pose = line.pose(best_s);
        found.aside = best;
    }
    return found;
}

std::optional<TrackPlaceFound> nearest_track_place(const scene::Scene& scene, const PieceSource& pieces, const glm::dvec3& position, const double reach,
                                                   const scene::Object* only) {
    std::optional<TrackPlaceFound> best;
    for (const auto* object : scene.ordered()) {
        if (only && object != only) continue;
        if (!is_track_object(*object) || object->parent() || !object->active_in_hierarchy()) continue;
        const auto paths = track_path_count(*object, pieces);
        for (std::uint32_t p = 0; p < paths; ++p) {
            const auto line = track_path(*object, p, pieces);
            if (!line || !line->pose) continue;
            // No point of a path is farther from its start than its length.
            if (!only && plan_distance(line->pose(0.0).position, position) > reach + line->length + 1.0) continue;
            auto found = nearest_on_path(*line, position);
            if (!found || found->aside > reach) continue;
            if (!best || found->aside < best->aside) {
                found->track = object->id();
                found->path = p;
                best = found;
            }
        }
    }
    return best;
}

TrackPathIndex index_track_paths(const scene::Scene& scene, const PieceSource& pieces) {
    TrackPathIndex index;
    for (const auto* object : scene.ordered()) {
        if (!is_track_object(*object) || object->parent() || !object->active_in_hierarchy()) continue;
        const auto paths = track_path_count(*object, pieces);
        for (std::uint32_t p = 0; p < paths; ++p) {
            auto line = track_path(*object, p, pieces);
            if (!line || !line->pose) continue;
            const auto start = line->pose(0.0).position;
            index.entries.push_back({object->id(), p, std::move(*line), start});
        }
    }
    return index;
}

std::optional<TrackPlaceFound> nearest_track_place(const TrackPathIndex& index, const glm::dvec3& position, const double reach) {
    std::optional<TrackPlaceFound> best;
    for (const auto& e : index.entries) {
        if (plan_distance(e.start, position) > reach + e.line.length + 1.0) continue;
        auto found = nearest_on_path(e.line, position);
        if (!found || found->aside > reach) continue;
        if (!best || found->aside < best->aside) {
            found->track = e.track;
            found->path = e.path;
            best = found;
        }
    }
    return best;
}

std::vector<TrackPlaceFound> track_places_within(const TrackPathIndex& index, const glm::dvec3& position, const double reach) {
    std::vector<TrackPlaceFound> out;
    for (const auto& e : index.entries) {
        if (plan_distance(e.start, position) > reach + e.line.length + 1.0) continue;
        auto found = nearest_on_path(e.line, position);
        if (!found || found->aside > reach) continue;
        found->track = e.track;
        found->path = e.path;
        out.push_back(*found);
    }
    std::sort(out.begin(), out.end(), [](const TrackPlaceFound& a, const TrackPlaceFound& b) { return a.aside < b.aside; });
    return out;
}

std::vector<TrackPlaceFound> track_places_within(const scene::Scene& scene, const PieceSource& pieces, const glm::dvec3& position, const double reach) {
    return track_places_within(index_track_paths(scene, pieces), position, reach);
}

TrackSpot spot_of(const TrackAttachment& attachment) noexcept { return {attachment.track.id, attachment.path, attachment.distance}; }

bool move_items(scene::Object& object, const PieceSource& pieces, const TrackSpot& before) {
    auto* post = object.get<TrackSpeedPost>();
    auto* crossing = object.get<TrackLevelCrossing>();
    const auto* a = object.get<TrackAttachment>();
    if ((!post && !crossing) || !a || spot_of(*a) == before) return false;
    const auto& scene = object.scene();
    const auto line_of = [&](const scene::ObjectId id, const std::uint32_t path) -> std::optional<TrackPathLine> {
        const auto* t = scene.find(id);
        auto line = t ? track_path(*t, path, pieces) : std::nullopt;
        if (line && !line->pose) line.reset();
        return line;
    };
    const auto now = line_of(a->track.id, a->path);
    const auto then = line_of(before.track, before.path);
    if (!now || !then) return false;
    const auto from = then->pose(before.distance), to = now->pose(a->distance);
    const double sense = std::cos(from.heading - to.heading) < 0.0 ? -1.0 : 1.0;
    bool moved = false;
    const auto move = [&](auto& item) {
        if (item.kept) return;
        if (item.track.id == before.track && item.path == before.path) {
            item.track = a->track;
            item.path = a->path;
            item.distance = std::clamp(a->distance + sense * (item.distance - before.distance), 0.0, now->length);
            moved = true;
            return;
        }
        const auto other = line_of(item.track.id, item.path);
        if (!other) return;
        const auto was = nearest_on_path(*other, from.position), is = nearest_on_path(*other, to.position);
        if (!was || !is || was->aside > 50.0 || is->aside > 50.0) return;
        item.distance = std::clamp(item.distance + is->distance - was->distance, 0.0, other->length);
        moved = true;
    };
    if (post)
        for (auto& item : post->items) move(item);
    if (crossing)
        for (auto& item : crossing->items) move(item);
    return moved;
}

bool follow_track(scene::Object& object, const PieceSource& pieces) {
    const auto* a = object.get<TrackAttachment>();
    if (!a) return false;
    const auto place = attached_place(object.scene(), *a, pieces);
    if (!place) return false;
    auto& t = object.transform();
    const glm::quat rotation = glm::normalize(glm::quat(place->rotation));
    const bool moved = glm::length(t.position - place->position) > 1e-6 || std::abs(glm::dot(t.rotation, rotation)) < 1.0f - 1e-7f;
    t.position = place->position;
    t.rotation = rotation;
    return moved;
}

bool reattach(scene::Object& object, const PieceSource& pieces, const double reach) {
    auto* a = object.get<TrackAttachment>();
    if (!a) return false;
    const auto& scene = object.scene();
    const auto& t = object.transform();
    // The way it faced: its heading less its turn.
    const auto v = glm::normalize(glm::dquat(t.rotation)) * glm::dvec3(0.0, 0.0, 1.0);
    const double facing = std::atan2(v.x, v.z) - a->turn * degrees;
    std::optional<TrackPlaceFound> found;
    if (const auto* track = scene.find(a->track.id))
        if (const auto line = track_path(*track, a->path, pieces))
            if ((found = nearest_on_path(*line, t.position))) {
                found->track = track->id();
                found->path = a->path;
            }
    // Its own path while it stands beside it (not past its ends, within
    // `reach`); else the nearest track's.
    bool beside = false;
    if (found) {
        const auto fw = forward_of(found->pose.heading);
        const double along = (t.position.x - found->pose.position.x) * fw.x + (t.position.z - found->pose.position.z) * fw.z;
        beside = found->aside <= reach && std::abs(along) <= 0.5;
    }
    if (!beside)
        if (auto other = nearest_track_place(scene, pieces, t.position, reach); other && (!found || other->aside + 1e-3 < found->aside)) found = other;
    if (!found) return false;
    a->track = reflect::ObjectRef{found->track};
    a->path = found->path;
    a->distance = found->distance;
    a->reversed = std::cos(facing - found->pose.heading) < 0.0;
    attach_offsets(*a, found->pose, t.position, glm::dquat(t.rotation));
    return true;
}

} // namespace openrts::track
