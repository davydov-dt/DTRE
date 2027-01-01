// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/placements.hpp>

#include <cmath>
#include <filesystem>
#include <numbers>
#include <string>

#include <openrts/scene/components.hpp>
#include <openrts/track/bundle.hpp>
#include <openrts/track/catenary.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/drawing.hpp>
#include <openrts/track/formula.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/model.hpp>

namespace openrts::track {
namespace {

constexpr double tile_size = formats::route_tile_size;
constexpr double tile_half = tile_size * 0.5;

using Tile = TrackPlacer::Tile;

Tile tile_of(const glm::dvec3& at) {
    return {static_cast<std::int32_t>(std::floor((at.x + tile_half) / tile_size)), static_cast<std::int32_t>(std::floor((at.z + tile_half) / tile_size))};
}

std::filesystem::path path_of(const std::string& text) { return std::filesystem::path(std::u8string(text.begin(), text.end())); }

// A contact line's pieces: the spans [first, last) of each, by its number
// (a mast alone: one of no spans).
std::size_t catenary_pieces(const std::size_t posts) { return posts < 2 ? posts : (posts - 2) / catenary_piece_spans + 1; }
std::pair<std::size_t, std::size_t> catenary_piece(const std::size_t index, const std::size_t posts) {
    const auto first = index * catenary_piece_spans;
    return {first, (std::min)(first + catenary_piece_spans, posts - 1)};
}
// Its place: the track at its middle mast.
glm::dvec3 catenary_origin(const CatenaryPosts& line, const std::size_t index) {
    const auto [first, last] = catenary_piece(index, line.posts.size());
    return line.posts[(first + last) / 2].pose.position;
}

bool same_posts(const std::span<const CatenaryPost> a, const std::span<const CatenaryPost> b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const CatenaryPost& x, const CatenaryPost& y) {
        return x.pose.position == y.pose.position && x.pose.heading == y.pose.heading && x.pose.grade == y.pose.grade && x.pose.cant == y.pose.cant
            && x.pose.curvature == y.pose.curvature && x.side == y.side && x.away == y.away && x.stagger == y.stagger && x.anchor == y.anchor && x.look == y.look
            && x.messenger_at == y.messenger_at && x.contact_at == y.contact_at;
    });
}

} // namespace

bool is_track_object(const scene::Object& object) {
    return object.get<TrackPiece>() || object.get<TrackAlignment>() || object.get<TrackFormula>();
}

const TrackPart* TrackParts::first(const scene::ObjectId object) const {
    const auto it = by_object.find(object);
    return it == by_object.end() ? nullptr : &parts[it->second];
}

const TrackPart* TrackParts::line_part(const scene::ObjectId object, const TrackPart::Kind kind, const std::size_t index) const {
    const auto it = by_object.find(object);
    if (it == by_object.end()) return nullptr;
    for (std::size_t i = it->second; i < parts.size() && parts[i].object == object; ++i)
        if (parts[i].kind == kind && parts[i].index == index) return &parts[i];
    return nullptr;
}

TrackParts track_parts(const scene::Scene& scene, const PieceSource& pieces) {
    TrackParts out;
    std::map<Tile, std::set<std::uint32_t>> used;
    const PlatformScene platforms(scene, pieces);
    const auto add = [&](const scene::Object& object, TrackPart part, const std::optional<std::uint32_t> preferred) {
        const auto tile = tile_of(part.position);
        part.object = object.id();
        part.tile_x = tile.first;
        part.tile_z = tile.second;
        auto& taken = used[tile];
        std::uint32_t uid = 0;
        if (preferred && !taken.contains(*preferred)) {
            uid = *preferred;
        } else {
            uid = track_uid_base | (static_cast<std::uint32_t>(object.id()) & track_uid_mask);
            while (taken.contains(uid)) uid = track_uid_base | ((uid + 1) & track_uid_mask);
        }
        taken.insert(uid);
        part.uid = uid;
        part.part = 0;
        if (const auto it = out.by_object.find(object.id()); it != out.by_object.end()) part.part = static_cast<std::uint32_t>(out.parts.size() - it->second);
        else out.by_object.emplace(object.id(), out.parts.size());
        out.parts.push_back(part);
    };
    for (const auto* object : scene.ordered()) {
        if (is_track_item_object(*object)) {
            const auto* link = object->get<scene::MstsLink>();
            if (link) out.replaced.emplace(link->tile_x, link->tile_z, link->uid);
            if (object->parent() || !object->active_in_hierarchy()) continue;
            const auto at = object->transform().position;
            std::optional<std::uint32_t> preferred;
            if (const auto tile = tile_of(at); link && tile.first == link->tile_x && tile.second == link->tile_z) preferred = link->uid;
            const auto kind = object->get<TrackSignal>()          ? TrackPart::Kind::signal
                              : object->get<TrackSpeedPost>()     ? TrackPart::Kind::speed_post
                              : object->get<TrackLevelCrossing>() ? TrackPart::Kind::level_crossing
                                                                  : TrackPart::Kind::attached;
            add(*object, {.kind = kind, .position = at}, preferred);
            continue;
        }
        if (const auto* body = object->get<TrackPlatformBody>()) {
            if (object->parent() || !object->active_in_hierarchy()) continue;
            auto line = std::make_shared<const PlatformLine>(*object, platforms);
            if (!line->ok()) continue;
            const auto count = platform_piece_count(line->length());
            for (std::size_t i = 0; i < count; ++i)
                add(*object, {.kind = TrackPart::Kind::platform, .index = i, .position = platform_piece_origin(*line, i)}, std::nullopt);
            const auto things = platform_things(*body, *line);
            for (std::size_t i = 0; i < things.size(); ++i)
                add(*object, {.kind = TrackPart::Kind::platform_thing, .index = i, .position = things[i].position}, std::nullopt);
            out.platforms.emplace(object->id(), std::move(line));
            continue;
        }
        if (is_fence_object(*object)) {
            if (object->parent() || !object->active_in_hierarchy()) continue;
            auto line = std::make_shared<const FenceLine>(*object, scene, pieces);
            if (!line->ok()) continue;
            for (std::size_t i = 0; i < fence_piece_count(line->length()); ++i)
                add(*object, {.kind = TrackPart::Kind::fence, .index = i, .position = fence_piece_origin(*line, i)}, std::nullopt);
            out.fences.emplace(object->id(), std::move(line));
            continue;
        }
        if (const auto* line = object->get<TrackCatenary>()) {
            if (object->parent() || !object->active_in_hierarchy()) continue;
            const auto posts = catenary_posts(*object, pieces);
            if (posts.posts.empty()) continue;
            const auto form = catenary_form(*line);
            if (const auto& only = posts.posts.front(); posts.posts.size() > 1 || draws_mast(only, form) || draws_bracket(only, form))
                for (std::size_t i = 0; i < catenary_pieces(posts.posts.size()); ++i)
                    add(*object, {.kind = TrackPart::Kind::catenary, .index = i, .position = catenary_origin(posts, i)}, std::nullopt);
            for (std::size_t i = 0; i < posts.posts.size(); ++i)
                if (!catenary_mast(*line, line->supports[posts.of[i]]).model.empty())
                    add(*object, {.kind = TrackPart::Kind::mast, .index = i, .position = mast_place(posts.posts[i], form) - glm::dvec3(0.0, catenary_rail_top, 0.0)},
                    std::nullopt);
            continue;
        }
        if (const auto* road = object->get<TrackRoad>()) {
            if (object->parent() || !object->active_in_hierarchy()) continue;
            const RoadLine line(*road);
            if (!line.ok()) continue;
            const auto count = road_piece_count(line.length());
            for (std::size_t i = 0; i < count; ++i) {
                const auto at = line.at(line.length() * (static_cast<double>(i) + 0.5) / static_cast<double>(count)).position;
                add(*object, {.kind = TrackPart::Kind::road, .index = i, .position = piece_point(object->transform(), at)}, std::nullopt);
            }
            continue;
        }
        if (!is_track_object(*object)) continue;
        const auto* link = object->get<scene::MstsLink>();
        if (link) out.replaced.emplace(link->tile_x, link->tile_z, link->uid);
        if (object->parent() || !object->active_in_hierarchy()) continue;
        // Its world file's UiD while it stays in that tile.
        const auto preferred = [&](const glm::dvec3& at) -> std::optional<std::uint32_t> {
            if (!link) return std::nullopt;
            const auto tile = tile_of(at);
            if (tile.first != link->tile_x || tile.second != link->tile_z) return std::nullopt;
            return link->uid;
        };
        const auto* alignment = object->get<TrackAlignment>();
        const auto* formula = alignment ? nullptr : object->get<TrackFormula>();
        if (object->get<TrackBundle>() && (alignment || formula)) {
            const auto shape = bundle_shape(*object, pieces);
            if (!shape || !shape->ok()) continue;
            for (std::size_t i = 0; i < shape->runs().size(); ++i)
                add(*object, {.kind = TrackPart::Kind::run, .index = i, .position = shape->runs()[i].samples.front().position}, std::nullopt);
            for (std::size_t i = 0; i < shape->links().size(); ++i)
                add(*object, {.kind = TrackPart::Kind::link, .index = i, .position = shape->links()[i].samples.front().position}, std::nullopt);
            for (std::size_t x = 0; x < shape->crossovers().size(); ++x)
                for (std::size_t p = 0; p < shape->crossovers()[x].pieces.size(); ++p)
                    add(*object, {.kind = TrackPart::Kind::crossover_piece, .index = (x << 2) | p, .position = shape->crossovers()[x].pieces[p].position},
                        std::nullopt);
            continue;
        }
        const auto at = object->transform().position;
        if (alignment) {
            if (alignment->points.size() < 2) continue;
            add(*object, {.kind = TrackPart::Kind::curve, .position = at}, preferred(at));
        } else if (formula) {
            if (!formula_shape(*formula)->ok()) continue;
            add(*object, {.kind = TrackPart::Kind::curve, .position = at}, preferred(at));
        } else {
            // A piece with no model: its paths drawn (an own piece's, till
            // its author gives it one); a mirrored one too (a model's
            // mirror is not drawn yet).
            const auto* model = object->get<scene::Model>();
            const auto* piece = object->get<TrackPiece>();
            if ((!model || model->file.path.empty() || (piece && piece->mirrored)) && piece && pieces) {
                if (const auto definition = pieces(*piece)) {
                    for (std::size_t k = 0; k < definition->paths.size(); ++k) {
                        const auto& start = definition->paths[k].start;
                        const auto where = piece_point(object->transform(), {start.x, start.y, start.z});
                        add(*object, {.kind = TrackPart::Kind::piece_path, .index = k, .position = where}, k == 0 ? preferred(where) : std::nullopt);
                    }
                    continue;
                }
            }
            add(*object, {.kind = TrackPart::Kind::piece, .position = at}, preferred(at));
        }
    }
    return out;
}

void TrackPlacer::clear() {
    curves_.clear();
    lines_.clear();
    catenaries_.clear();
    roads_.clear();
    platforms_.clear();
    fences_.clear();
}

TrackPlacer::Result TrackPlacer::place(const scene::Scene& scene, const PieceSource& pieces) {
    Result result;
    result.parts = track_parts(scene, pieces);
    std::set<scene::ObjectId> present, present_lines, present_catenaries, present_roads;
    std::optional<RoadScene> road_scene; // made for the first road
    // The contact line being placed: its masts, worked out once for its parts.
    std::pair<scene::ObjectId, CatenaryPosts> line_posts;
    const auto posts_of = [&](const scene::Object& object) -> const CatenaryPosts& {
        if (line_posts.first != object.id()) line_posts = {object.id(), catenary_posts(object, pieces)};
        return line_posts.second;
    };
    const auto emit = [&](const TrackPart& part, formats::WorldObjectPlacement p) {
        p.uid = part.uid;
        p.position.tile_x = part.tile_x;
        p.position.tile_z = part.tile_z;
        p.position.x = static_cast<float>(part.position.x - part.tile_x * tile_size);
        p.position.y = static_cast<float>(part.position.y);
        p.position.z = static_cast<float>(part.position.z - part.tile_z * tile_size);
        result.tiles[{part.tile_x, part.tile_z}].push_back({part, std::move(p)});
    };
    const auto& parts = result.parts.parts;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& part = parts[i];
        const auto* object = scene.find(part.object);
        if (!object) continue;
        const auto& t = object->transform();
        switch (part.kind) {
        case TrackPart::Kind::piece: {
            const auto* model = object->get<scene::Model>();
            if (!model || model->file.path.empty()) break;
            formats::WorldObjectPlacement p;
            p.kind = formats::WorldObjectKind::track;
            p.shape_file = path_of(model->file.path);
            p.rotation = {-t.rotation.x, -t.rotation.y, -t.rotation.z, t.rotation.w};
            emit(part, std::move(p));
            break;
        }
        case TrackPart::Kind::curve: {
            auto& c = curves_[object->id()];
            present.insert(object->id());
            if (const auto* alignment = object->get<TrackAlignment>()) {
                if (!c.curve || c.formula || c.points != alignment->points || c.profile != alignment->profile || c.position != t.position
                    || c.rotation != t.rotation) {
                    c.formula.reset();
                    c.points = alignment->points;
                    c.profile = alignment->profile;
                    c.position = t.position;
                    c.rotation = t.rotation;
                    const AlignmentShape shape(*alignment);
                    c.curve = std::make_shared<const formats::TrackCurve>(alignment_curve(shape, t));
                }
            } else if (const auto* formula = object->get<TrackFormula>()) {
                const auto shape = formula_shape(*formula);
                if (!shape->ok()) break;
                if (!c.curve || c.formula != shape || c.position != t.position || c.rotation != t.rotation) {
                    c.points.clear();
                    c.profile.clear();
                    c.formula = shape;
                    c.position = t.position;
                    c.rotation = t.rotation;
                    c.curve = std::make_shared<const formats::TrackCurve>(formula_curve(*shape, t));
                }
            }
            if (!c.curve) break;
            // Its curve's samples carry the rotation: placed unturned.
            formats::WorldObjectPlacement p;
            p.kind = formats::WorldObjectKind::dynamic_track;
            p.track_curve = c.curve;
            emit(part, std::move(p));
            break;
        }
        case TrackPart::Kind::signal: {
            const auto* model = object->get<scene::Model>();
            const auto* signal = object->get<TrackSignal>();
            if (!model || model->file.path.empty() || !signal) break;
            formats::WorldObjectPlacement p;
            p.kind = formats::WorldObjectKind::signal;
            p.shape_file = path_of(model->file.path);
            p.rotation = {-t.rotation.x, -t.rotation.y, -t.rotation.z, t.rotation.w};
            p.scale = {t.scale.x, t.scale.y, t.scale.z};
            p.signal_sub_objects = signal->sub_objects;
            // A head with no number yet (the build gives it one): no item.
            for (const auto& head : signal->heads) p.signal_units.push_back({head.sub_object, head.item.value_or(0xFFFFFFFFu)});
            p.static_flags = signal->static_flags;
            p.collide_flags = signal->collide_flags;
            emit(part, std::move(p));
            break;
        }
        case TrackPart::Kind::attached: {
            const auto* model = object->get<scene::Model>();
            if (!model || model->file.path.empty()) break;
            formats::WorldObjectPlacement p;
            p.kind = formats::WorldObjectKind::static_object;
            p.shape_file = path_of(model->file.path);
            p.rotation = {-t.rotation.x, -t.rotation.y, -t.rotation.z, t.rotation.w};
            p.scale = {t.scale.x, t.scale.y, t.scale.z};
            emit(part, std::move(p));
            break;
        }
        case TrackPart::Kind::speed_post: {
            const auto* model = object->get<scene::Model>();
            const auto* post = object->get<TrackSpeedPost>();
            if (!model || model->file.path.empty() || !post) break;
            formats::WorldObjectPlacement p;
            p.kind = formats::WorldObjectKind::speed_post;
            p.shape_file = path_of(model->file.path);
            p.rotation = {-t.rotation.x, -t.rotation.y, -t.rotation.z, t.rotation.w};
            p.scale = {t.scale.x, t.scale.y, t.scale.z};
            // An item with no number yet (the build gives it one): not named.
            for (const auto& item : post->items)
                if (item.item) p.rail_items.push_back(*item.item);
            p.speed_digit_texture = post->digit_texture;
            for (const auto& plate : post->plates) p.speed_signs.push_back({plate.x, plate.y, plate.z, plate.turn});
            p.speed_text_size = post->text_size;
            p.static_flags = post->static_flags;
            p.collide_flags = post->collide_flags;
            // A two-sided post: each plate's number by the way it faces
            // (the trains its attachment faces: its heading less its turn).
            if (post->front_number || post->back_number) {
                const auto forward = glm::dquat(t.rotation) * glm::dvec3(0.0, 0.0, 1.0);
                double travel = std::atan2(forward.x, forward.z);
                if (const auto* a = object->get<TrackAttachment>()) travel -= a->turn * std::numbers::pi / 180.0;
                p.speed_sign_texts = speed_post_plate_texts(*post, t.rotation, travel);
            }
            emit(part, std::move(p));
            break;
        }
        case TrackPart::Kind::level_crossing: {
            const auto* model = object->get<scene::Model>();
            const auto* crossing = object->get<TrackLevelCrossing>();
            if (!model || model->file.path.empty() || !crossing) break;
            formats::WorldObjectPlacement p;
            p.kind = formats::WorldObjectKind::level_crossing;
            p.shape_file = path_of(model->file.path);
            p.rotation = {-t.rotation.x, -t.rotation.y, -t.rotation.z, t.rotation.w};
            p.scale = {t.scale.x, t.scale.y, t.scale.z};
            p.crossing_parameters = crossing->parameters;
            p.crash_probability = crossing->crash_probability;
            p.crossing_flags = crossing->flags;
            p.crossing_tracks = crossing->tracks;
            p.crossing_timing = crossing->timing;
            // An item with no number yet (the build gives it one): not named.
            for (const auto& item : crossing->items)
                if (item.item) p.rail_items.push_back(*item.item);
            p.road_items = crossing->road_items;
            p.static_flags = crossing->static_flags;
            p.collide_flags = crossing->collide_flags;
            emit(part, std::move(p));
            break;
        }
        case TrackPart::Kind::piece_path: {
            const auto* piece = object->get<TrackPiece>();
            const auto definition = piece && pieces ? pieces(*piece) : nullptr;
            if (!definition || part.index >= definition->paths.size()) break;
            const auto& path = definition->paths[part.index];
            const double length = path_length(path);
            if (!(length > 0.0)) break;
            std::vector<double> at;
            for (double s = 0.0; s < length; s += 1.0) at.push_back(s);
            at.push_back(length);
            const auto rotation = glm::normalize(glm::dquat(t.rotation));
            const auto pose = [&](const double s) {
                const auto p = path_pose(path, s);
                TrackPose out;
                out.position = piece_point(t, {p.position.x, path.start.y, p.position.y});
                const auto d = rotation * glm::dvec3{std::sin(p.heading), 0.0, std::cos(p.heading)};
                out.heading = std::atan2(d.x, d.z);
                out.grade = d.y / (std::max)(std::hypot(d.x, d.z), 1e-9);
                return out;
            };
            formats::WorldObjectPlacement p;
            p.kind = formats::WorldObjectKind::dynamic_track;
            p.track_curve = std::make_shared<const formats::TrackCurve>(sampled_curve(at, pose, part.position));
            emit(part, std::move(p));
            break;
        }
        case TrackPart::Kind::catenary: {
            const auto* line = object->get<TrackCatenary>();
            const auto& posts = posts_of(*object).posts;
            if (!line || part.index >= catenary_pieces(posts.size())) break;
            const auto [first, last] = catenary_piece(part.index, posts.size());
            const auto of = std::span(posts).subspan(first, last - first + 1);
            const auto form = catenary_form(*line);
            const bool from_start = first == 0, to_end = last + 1 == posts.size();
            auto& kept = catenaries_[object->id()];
            present_catenaries.insert(object->id());
            if (kept.size() <= part.index) kept.resize(part.index + 1);
            auto& c = kept[part.index];
            if (!c.shape || !(c.form == form) || c.origin != part.position || c.from_start != from_start || c.to_end != to_end || !same_posts(c.posts, of)) {
                c.posts.assign(of.begin(), of.end());
                c.form = form;
                c.origin = part.position;
                c.from_start = from_start;
                c.to_end = to_end;
                c.shape = std::make_shared<const formats::CatenaryShape>(catenary_shape(posts, first, last, form, part.position));
            }
            formats::WorldObjectPlacement p;
            p.kind = formats::WorldObjectKind::gantry;
            p.catenary = c.shape;
            emit(part, std::move(p));
            break;
        }
        case TrackPart::Kind::mast: {
            const auto* line = object->get<TrackCatenary>();
            const auto& now = posts_of(*object);
            if (!line || part.index >= now.posts.size()) break;
            const auto& post = now.posts[part.index];
            const auto mast = catenary_mast(*line, line->supports[now.of[part.index]]);
            if (mast.model.empty()) break;
            const double yaw = post.pose.heading + (post.side < 0 ? std::numbers::pi : 0.0) + mast.turn * std::numbers::pi / 180.0;
            const glm::quat q(glm::angleAxis(yaw, glm::dvec3(0.0, 1.0, 0.0)));
            formats::WorldObjectPlacement p;
            p.kind = formats::WorldObjectKind::static_object;
            p.shape_file = path_of(mast.model);
            p.rotation = {-q.x, -q.y, -q.z, q.w};
            emit(part, std::move(p));
            break;
        }
        case TrackPart::Kind::road: {
            const auto* road = object->get<TrackRoad>();
            if (!road) break;
            if (!road_scene) road_scene.emplace(scene);
            auto& kept = roads_[object->id()];
            if (present_roads.insert(object->id()).second) {
                const auto key = road_scene->key(*object);
                if (kept.key != key || kept.shapes.empty()) {
                    kept.key = key;
                    kept.shapes.clear();
                    kept.origins.clear();
                    const RoadShape shape(*road, *road_scene->line(object->id()), road_scene->setting(*object));
                    for (std::size_t k = 0; k < shape.pieces(); ++k) {
                        kept.origins.push_back(shape.piece_origin(k));
                        kept.shapes.push_back(std::make_shared<const formats::StructureShape>(shape.piece(k)));
                    }
                }
            }
            if (part.index >= kept.shapes.size() || kept.shapes[part.index]->parts.empty()) break;
            formats::WorldObjectPlacement p;
            p.kind = formats::WorldObjectKind::static_object;
            p.structure = kept.shapes[part.index];
            p.rotation = {-t.rotation.x, -t.rotation.y, -t.rotation.z, t.rotation.w};
            p.scale = {t.scale.x, t.scale.y, t.scale.z};
            emit(part, std::move(p));
            break;
        }
        case TrackPart::Kind::fence: {
            const auto* fence = object->get<TrackFence>();
            const auto line = result.parts.fences.find(object->id());
            if (!fence || line == result.parts.fences.end()) break;
            auto& kept = fences_[object->id()];
            if (kept.shapes.empty() || kept.line != line->second->key() || kept.base != t.position.y || !(kept.fields == *fence)) {
                kept.line = line->second->key();
                kept.base = t.position.y;
                kept.fields = *fence;
                kept.shapes.clear();
                const FenceShape shape(*fence, line->second);
                for (std::size_t k = 0; k < shape.pieces(); ++k) kept.shapes.push_back(std::make_shared<const formats::StructureShape>(shape.piece(k)));
            }
            if (part.index >= kept.shapes.size() || kept.shapes[part.index]->parts.empty()) break;
            formats::WorldObjectPlacement p;
            p.kind = formats::WorldObjectKind::static_object;
            p.structure = kept.shapes[part.index];
            emit(part, std::move(p));
            break;
        }
        case TrackPart::Kind::platform:
        case TrackPart::Kind::platform_thing: {
            const auto* body = object->get<TrackPlatformBody>();
            const auto line = result.parts.platforms.find(object->id());
            if (!body || line == result.parts.platforms.end()) break;
            auto& kept = platforms_[object->id()];
            if (kept.shapes.empty() || kept.line != line->second->key() || !(kept.fields == *body)) {
                kept.line = line->second->key();
                kept.fields = *body;
                kept.shapes.clear();
                const PlatformShape shape(*body, line->second);
                for (std::size_t k = 0; k < shape.pieces(); ++k) kept.shapes.push_back(std::make_shared<const formats::StructureShape>(shape.piece(k)));
                kept.things = platform_things(*body, *line->second);
            }
            formats::WorldObjectPlacement p;
            p.kind = formats::WorldObjectKind::static_object;
            if (part.kind == TrackPart::Kind::platform) {
                if (part.index >= kept.shapes.size() || kept.shapes[part.index]->parts.empty()) break;
                p.structure = kept.shapes[part.index];
            } else {
                if (part.index >= kept.things.size()) break;
                const auto& thing = kept.things[part.index];
                p.shape_file = path_of(body->things[thing.thing].model.path);
                const glm::quat q(glm::angleAxis(thing.heading, glm::dvec3(0.0, 1.0, 0.0)));
                p.rotation = {-q.x, -q.y, -q.z, q.w};
            }
            emit(part, std::move(p));
            break;
        }
        case TrackPart::Kind::run:
        case TrackPart::Kind::link:
        case TrackPart::Kind::crossover_piece: {
            const auto shape = bundle_shape(*object, pieces);
            if (!shape || !shape->ok()) break;
            auto& line = lines_[object->id()];
            present_lines.insert(object->id());
            if (line.shape != shape) {
                line.shape = shape;
                line.runs.clear();
                for (const auto& run : shape->runs())
                    line.runs.push_back(std::make_shared<const formats::TrackCurve>(bundle_curve(run, run.samples.front().position)));
                for (const auto& link : shape->links())
                    line.runs.push_back(std::make_shared<const formats::TrackCurve>(bundle_curve(link, link.samples.front().position)));
            }
            formats::WorldObjectPlacement p;
            if (part.kind == TrackPart::Kind::crossover_piece) {
                const auto x = part.index >> 2, n = part.index & 3;
                if (x >= shape->crossovers().size() || n >= shape->crossovers()[x].pieces.size()) break;
                const auto& piece = shape->crossovers()[x].pieces[n];
                if (!piece.piece || piece.piece->model.path.empty()) break;
                p.kind = formats::WorldObjectKind::track;
                p.shape_file = path_of(piece.piece->model.path);
                const glm::quat q(glm::normalize(piece.rotation));
                p.rotation = {-q.x, -q.y, -q.z, q.w};
            } else {
                const auto k = part.kind == TrackPart::Kind::run ? part.index : shape->runs().size() + part.index;
                if (k >= line.runs.size()) break;
                p.kind = formats::WorldObjectKind::dynamic_track;
                p.track_curve = line.runs[k];
            }
            emit(part, std::move(p));
            break;
        }
        }
    }
    std::erase_if(curves_, [&](const auto& c) { return !present.contains(c.first); });
    std::erase_if(lines_, [&](const auto& c) { return !present_lines.contains(c.first); });
    std::erase_if(catenaries_, [&](const auto& c) { return !present_catenaries.contains(c.first); });
    std::erase_if(roads_, [&](const auto& c) { return !present_roads.contains(c.first); });
    std::erase_if(platforms_, [&](const auto& c) { return !result.parts.platforms.contains(c.first); });
    std::erase_if(fences_, [&](const auto& c) { return !result.parts.fences.contains(c.first); });
    return result;
}

} // namespace openrts::track
