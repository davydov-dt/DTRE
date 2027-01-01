// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "track_move.hpp"

#include "track_object_common.hpp"

#include <openrts/core/json5.hpp>
#include <openrts/track/geometry.hpp>
#include <openrts/track/model.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/track/road.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>

namespace openrts::editor {

namespace json5 = core::json5;
namespace look = ui::look;
using objects_common::bool_of;
using objects_common::degrees;
using objects_common::label_at;
using objects_common::number_of;
using objects_common::pi;
using objects_common::picture_of;
using ui::tr;
using ui::trf;

namespace {

// Ends this near are one (the Track tool's).
constexpr double join_gap = 0.01;
constexpr double join_kink = 0.5 * degrees;
// The gizmo stands on an end no farther than this from the eye.
constexpr double handle_within = 400.0;
constexpr ImU32 colour_parted = IM_COL32(255, 160, 70, 255);
constexpr ImU32 colour_joined = IM_COL32(90, 230, 110, 255);

[[nodiscard]] glm::dvec3 turned(const glm::dvec3& v, const double by) {
    const double c = std::cos(by), s = std::sin(by);
    return {v.x * c + v.z * s, v.y, v.z * c - v.x * s};
}

[[nodiscard]] std::optional<track::TrackPathLine> line_of(World& world, const scene::Object& object) {
    if (track::is_track_object(object)) {
        auto line = track::track_path(object, 0, world.track_pieces());
        if (line && line->pose && line->length > 0.0) return line;
        return std::nullopt;
    }
    if (const auto* road = object.get<track::TrackRoad>()) {
        const auto line = std::make_shared<track::RoadLine>(track::RoadLine(*road).moved(object.transform(), scene::Transform{}));
        if (!line->ok()) return std::nullopt;
        return track::TrackPathLine{line->length(), [line](const double s) {
                                        const auto p = line->plan(s);
                                        return track::TrackPose{.position = {p.position.x, line->height(s), p.position.y}, .heading = p.heading};
                                    }};
    }
    return std::nullopt;
}

} // namespace

glm::dvec3 TrackMove::Motion::of(const glm::dvec3& place) const { return about + by + turned(place - about, turn); }

track::Connector TrackMove::moved(const track::Connector& connector, const Motion& motion) {
    auto out = connector;
    out.position = motion.of(connector.position);
    out.heading = track::wrap_angle(connector.heading + motion.turn);
    return out;
}

bool TrackMove::takes(const scene::Object& object) {
    return track::is_track_object(object) || object.get<track::TrackAttachment>() || object.get<track::TrackRoad>();
}

std::vector<ObjectKey> TrackMove::moved_of(World& world, const std::span<const ObjectKey> keys) {
    std::vector<ObjectKey> out;
    for (const auto& key : keys) {
        if (!key.scene.track) {
            out.push_back(key);
            continue;
        }
        const auto* object = world.find(key);
        if (!object || !takes(*object)) continue;
        const auto* on = object->get<track::TrackAttachment>();
        if (on && std::find(keys.begin(), keys.end(), ObjectKey{key.scene, on->track.id}) != keys.end()) continue;
        out.push_back(key);
    }
    return out;
}

std::optional<TrackMove::Handle> TrackMove::handle(World& world, const ObjectKey& key, const EditCamera& camera, const bool centre) {
    if (!key.scene.track) return std::nullopt;
    if (handle_key_ != key || handle_revision_ != world.track_revision() || handle_centre_ != centre) {
        const auto* object = world.find(key);
        auto line = object ? line_of(world, *object) : std::nullopt;
        if (handle_key_ != key || handle_centre_ != centre) handle_at_.reset();
        handle_key_ = key;
        handle_revision_ = world.track_revision();
        handle_centre_ = centre;
        line_ = line ? std::move(*line) : track::TrackPathLine{};
    }
    if (!line_.pose) return std::nullopt;
    if (handle_at_) handle_at_ = std::clamp(*handle_at_, 0.0, line_.length);
    const auto picture = picture_of(camera, {0.0f, 0.0f}, {1.0f, 1.0f});
    // How well a place is seen: from the picture's middle, and near.
    const auto seen = [&](const double s) -> std::optional<double> {
        const auto place = line_.pose(s).position;
        const auto at = picture.at(place);
        if (!at || at->x < 0.06f || at->x > 0.94f || at->y < 0.08f || at->y > 0.92f) return std::nullopt;
        const double off = glm::length(place - picture.eye);
        return std::hypot(at->x - 0.5, at->y - 0.5) + off / 1500.0;
    };
    const auto near_enough = [&](const double s) { return seen(s) && glm::length(line_.pose(s).position - picture.eye) < handle_within; };
    if (!handle_at_ || !seen(*handle_at_)) {
        const double wanted = centre ? line_.length * 0.5 : 0.0;
        std::optional<double> best;
        if (near_enough(wanted)) best = wanted;
        else if (!centre && near_enough(line_.length)) best = line_.length;
        else {
            // (A long line's places first a few metres apart round the eye.)
            const int parts = std::clamp(static_cast<int>(line_.length / 5.0), 8, 4000);
            double least = 1e9;
            for (int i = 0; i <= parts; ++i) {
                const double s = line_.length * i / parts;
                if (const auto how = seen(s); how && *how < least) {
                    least = *how;
                    best = s;
                }
            }
        }
        if (best) handle_at_ = best;
        else if (!handle_at_) handle_at_ = wanted;
    }
    const auto pose = line_.pose(*handle_at_);
    return Handle{pose.position, pose.heading};
}

bool TrackMove::begin(World& world, const std::span<const ObjectKey> keys) {
    moved_.clear();
    ends_.clear();
    targets_.clear();
    motion_ = {};
    going_ = false;
    std::set<scene::ObjectId> ids;
    for (const auto& key : keys) {
        auto* object = key.scene.track ? world.find(key) : nullptr;
        if (!object || !takes(*object)) continue;
        world.touch_tree(key);
        const auto pose = scene::world_pose(*object);
        moved_.push_back({key, pose.position, glm::dquat(pose.rotation)});
        ids.insert(key.id);
    }
    if (moved_.empty()) return false;
    going_ = true;
    if (const auto* scene = world.scene(SceneKey::track_scene())) {
        const auto all = track::track_connectors(*scene, world.track_pieces());
        std::map<std::pair<scene::ObjectId, std::uint32_t>, const track::NetworkConnector*> by_place;
        for (const auto& c : all) by_place.emplace(std::pair{c.object, c.index}, &c);
        for (const auto& c : all) {
            const bool ours = ids.contains(c.object);
            const bool to_ours = c.joint.joined() && ids.contains(c.joint.object.id);
            if (!ours) {
                // (The end a joint with ours leaves free is not one to land on: it is where it was.)
                if (!c.joint.joined()) targets_.push_back(c.connector);
                continue;
            }
            End end{.object = c.object, .index = c.index, .connector = c.connector, .within = to_ours};
            if (c.joint.joined() && !to_ours)
                if (const auto it = by_place.find({c.joint.object.id, c.joint.connector}); it != by_place.end()) {
                    end.neighbour = it->second->connector;
                    const auto fit = track::joint_fit(c.connector, *end.neighbour);
                    end.gap = fit.gap;
                    end.kink = fit.kink;
                }
            ends_.push_back(std::move(end));
        }
    }
    return true;
}

TrackMove::Motion TrackMove::put(World& world, const Motion& wanted, const std::optional<double> metres_per_pixel) {
    auto motion = wanted;
    if (metres_per_pixel && magnet_ && magnet_->on) {
        // The end nearest to where it lands, for how near each may.
        double least = 1.0;
        std::optional<std::pair<track::Connector, track::Connector>> landing; // ours as moved, there
        const auto try_on = [&](const track::Connector& own, const track::Connector& there, const double reach) {
            const auto at = moved(own, wanted);
            const double off = std::hypot(at.position.x - there.position.x, at.position.z - there.position.z);
            if (!(off < reach) || off / reach >= least) return;
            if (std::abs(at.position.y - there.position.y) > (std::max)(reach, 3.0)) return;
            if (std::abs(track::wrap_angle(there.heading + pi - at.heading)) > magnet_->angle * degrees) return;
            least = off / reach;
            landing = {at, there};
        };
        const double pixels = magnet_->radius_pixels * *metres_per_pixel;
        for (const auto& end : ends_) {
            if (end.within) continue;
            // Back where it was: only a little way, a small move is a move.
            if (end.neighbour && end.gap <= join_gap) try_on(end.connector, *end.neighbour, (std::min)(pixels, 0.5));
            for (const auto& there : targets_) try_on(end.connector, there, (std::max)(magnet_->radius, pixels));
        }
        if (landing) {
            const auto& [own, there] = *landing;
            const double more = track::wrap_angle(there.heading + pi - own.heading);
            motion.turn = track::wrap_angle(wanted.turn + more);
            motion.by = there.position + turned(wanted.about + wanted.by - own.position, more) - wanted.about;
        }
    }
    motion_ = motion;
    const auto turn = glm::angleAxis(motion.turn, glm::dvec3{0.0, 1.0, 0.0});
    for (const auto& was : moved_) {
        auto* object = world.find(was.key);
        if (!object) continue;
        auto pose = scene::world_pose(*object);
        pose.position = motion.of(was.position);
        pose.rotation = glm::normalize(glm::quat(motion.turn == 0.0 ? was.rotation : turn * was.rotation));
        scene::set_world_pose(*object, pose);
    }
    world.changed(SceneKey::track_scene());
    return motion;
}

TrackMove::Ends TrackMove::finish(World& world) {
    Ends out;
    if (!going_) return out;
    going_ = false;
    auto* scene = world.scene(SceneKey::track_scene());
    if (!scene) return out;
    const auto& pieces = world.track_pieces();
    std::set<scene::ObjectId> ids;
    for (const auto& m : moved_) ids.insert(m.key.id);
    const auto all = track::track_connectors(*scene, pieces);
    const auto at = [&](const scene::ObjectId object, const std::uint32_t index) -> const track::NetworkConnector* {
        for (const auto& c : all)
            if (c.object == object && c.index == index) return &c;
        return nullptr;
    };
    std::vector<const track::NetworkConnector*> open;
    for (const auto& end : ends_) {
        auto* object = scene->find(end.object);
        const auto* now = object ? at(end.object, end.index) : nullptr;
        if (!now || end.within) continue;
        if (now->joint.joined()) {
            const auto* there = at(now->joint.object.id, now->joint.connector);
            const auto fit = there ? track::joint_fit(now->connector, there->connector) : track::JointFit{};
            // (One that did not meet before stays while it is no worse.)
            if (there && fit.gap <= (std::max)(join_gap, end.gap + 1e-4) && fit.kink <= (std::max)(join_kink, end.kink + 1e-6)) continue;
            const ObjectKey neighbour{SceneKey::track_scene(), now->joint.object.id};
            if (world.find(neighbour)) world.touch(neighbour);
            track::unjoin(*scene, *object, end.index);
            ++out.parted;
        }
        open.push_back(now);
    }
    std::set<const track::NetworkConnector*> taken;
    for (const auto* own : open)
        for (const auto& there : all) {
            if (ids.contains(there.object) || taken.contains(&there)) continue;
            auto* other = scene->find(there.object);
            const auto* back = other ? track::joint_of(static_cast<const scene::Object&>(*other), there.index) : nullptr;
            if (!other || (back && back->joined())) continue;
            const auto fit = track::joint_fit(own->connector, there.connector);
            if (fit.gap > join_gap || fit.kink > join_kink) continue;
            world.touch({SceneKey::track_scene(), there.object});
            if (track::join(*scene->find(own->object), own->index, *other, there.index)) ++out.joined;
            taken.insert(&there);
            break;
        }
    if (out.parted + out.joined > 0) world.changed(SceneKey::track_scene());
    return out;
}

std::string TrackMove::words(const Ends& ends) {
    std::string text;
    if (ends.parted > 0) text = trf("Joints parted: %zu", ends.parted);
    if (ends.joined > 0) text += (text.empty() ? std::string() : std::string(". ")) + trf("Joints made: %zu", ends.joined);
    return text;
}

void TrackMove::draw(const EditCamera& camera, const ImVec2 pos, const ImVec2 size) const {
    if (!going_ || !camera.valid) return;
    const auto picture = picture_of(camera, pos, size);
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
    Ends ends;
    std::optional<ImVec2> beside;
    const auto ring = [&](const glm::dvec3& place, const ImU32 colour, const bool full) {
        const auto p = picture.at(place);
        if (!p) return;
        if (full) list->AddCircleFilled(*p, look::px(5.0f), colour);
        list->AddCircle(*p, look::px(8.0f), colour, 0, look::px(2.0f));
        if (!beside) beside = p;
    };
    for (const auto& end : ends_) {
        if (end.within) continue;
        const auto now = moved(end.connector, motion_);
        if (end.neighbour) {
            const auto fit = track::joint_fit(now, *end.neighbour);
            if (fit.gap <= (std::max)(join_gap, end.gap + 1e-4) && fit.kink <= (std::max)(join_kink, end.kink + 1e-6)) continue;
            ++ends.parted;
            const auto a = picture.at(now.position), b = picture.at(end.neighbour->position);
            if (a && b) list->AddLine(*a, *b, colour_parted, look::px(1.5f));
            ring(now.position, colour_parted, false);
            ring(end.neighbour->position, colour_parted, false);
        }
        for (const auto& there : targets_) {
            const auto fit = track::joint_fit(now, there);
            if (fit.gap > join_gap || fit.kink > join_kink) continue;
            ++ends.joined;
            ring(now.position, colour_joined, true);
            break;
        }
    }
    if (const auto text = words(ends); !text.empty())
        if (const auto p = beside ? beside : picture.at(motion_.about + motion_.by)) label_at(list, *p, text);
    list->PopClipRect();
}

std::string TrackMove::tool_line(World& world, const Tool tool) {
    if (!world.active() || (tool != Tool::move && tool != Tool::rotate && tool != Tool::scale)) return {};
    if (line_revision_ == world.revision() && line_tool_ == static_cast<int>(tool)) return line_text_;
    line_revision_ = world.revision();
    line_tool_ = static_cast<int>(tool);
    line_text_.clear();
    std::set<scene::ObjectId> ids;
    bool track = false, theirs = false, others = false;
    for (const auto& key : world.choice()) {
        const auto* object = world.find(key);
        if (!object) continue;
        if (!key.scene.track) {
            others = true;
        } else if (track::is_track_object(*object)) {
            track = true;
            ids.insert(key.id);
        } else if (!takes(*object)) {
            theirs = true;
        } else {
            track = track || tool == Tool::scale;
        }
    }
    if (tool == Tool::scale) {
        if (track || theirs) line_text_ = tr("Track is not scaled: its length and radius are in its parts");
        return line_text_;
    }
    if (theirs && !track && !others && world.choice().size() == 1) return line_text_ = tr("This one goes with its track: move the track");
    if (ids.empty()) return line_text_;
    const auto* scene = world.scene(SceneKey::track_scene());
    std::size_t joints = 0;
    for (const auto id : ids)
        if (const auto* object = scene ? scene->find(id) : nullptr)
            for (const auto& c : track::object_connectors(*object, world.track_pieces()))
                if (c.joint.joined() && !ids.contains(c.joint.object.id)) ++joints;
    line_text_ = tool == Tool::move ? tr("Drag an arrow or a square; a free end lands on another's") : tr("Drag the ring; a free end lands on another's");
    if (joints > 0) line_text_ += ". " + trf("Joints with the neighbours: %zu, moved away they part", joints);
    return line_text_;
}

void TrackMove::add_tools(mcp::Endpoint& endpoint, World& world) {
    endpoint.add_tool(
        {.name = "track_move",
         .title = "Move and turn track",
         .description =
             "Track objects, objects on the track (signals, posts, platforms) and roads moved and turned together, as the Move and Turn tools do, one step "
             "of the undo: turned about the vertical by turn degrees (clockwise from above) about a place, then moved by metres. What stands on a track "
             "moved goes with it. Joints with track not listed part when the ends no longer meet; ends that meet are joined; magnet true lands a free end "
             "on another track's free end within reach (the Track tool's settings). Answers the joints parted and made and where each object is.",
         .input_schema =
             mcp::object_schema({{"objects", mcp::typed_schema("array", "Their numbers in the track scene.")},
                                 {"east", mcp::typed_schema("number", "m to the east (0 default).")},
                                 {"up", mcp::typed_schema("number", "m up (0 default).")},
                                 {"north", mcp::typed_schema("number", "m to the north (0 default).")},
                                 {"turn", mcp::typed_schema("number", "Degrees, clockwise from above (0 default).")},
                                 {"about", mcp::typed_schema("array", "[x, z] in the route's metres to turn about (default: the first object's place).")},
                                 {"magnet", mcp::typed_schema("boolean", "Land a free end near another's (default false).")}},
                                {"objects"}),
         .changes = true,
         .call = [this, &world](const json5::Value& args, const mcp::Reply& reply) {
             if (!world.active()) return reply(mcp::text_result("no project's route is shown", true));
             if (world.stepping()) return reply(mcp::text_result("a gesture is under way in the editor: try again", true));
             std::vector<ObjectKey> keys;
             if (const auto* list = args.find("objects"); list && list->is_array())
                 for (const auto& item : list->items)
                     if (item.is_number()) keys.push_back({SceneKey::track_scene(), static_cast<scene::ObjectId>(item.number)});
             for (const auto& key : keys) {
                 const auto* object = world.find(key);
                 if (!object) return reply(mcp::text_result("no object " + std::to_string(key.id) + " in the track scene", true));
                 if (!takes(*object)) return reply(mcp::text_result("object " + std::to_string(key.id) + " goes with its track: move the track", true));
                 if (const auto why = world.why_fixed(key); !why.empty()) return reply(mcp::text_result(why, true));
             }
             if (keys.empty()) return reply(mcp::text_result("objects: at least one is needed", true));
             const auto chosen = moved_of(world, keys);
             Motion motion{.by = {number_of(args.find("east"), 0.0), number_of(args.find("up"), 0.0), number_of(args.find("north"), 0.0)},
                           .turn = number_of(args.find("turn"), 0.0) * degrees};
             if (!std::isfinite(motion.turn + motion.by.x + motion.by.y + motion.by.z)) return reply(mcp::text_result("numbers are needed", true));
             if (!begin(world, chosen)) return reply(mcp::text_result("nothing to move", true));
             motion.about = moved_.front().position;
             if (const auto* about = args.find("about"); about && about->is_array() && about->items.size() == 2) {
                 motion.about.x = number_of(&about->items[0], motion.about.x);
                 motion.about.z = number_of(&about->items[1], motion.about.z);
             }
             const auto done = put(world, motion, bool_of(args.find("magnet"), false) ? std::optional(0.0) : std::nullopt);
             const auto ends = finish(world);
             world.set_step_prefix("MCP: ");
             world.commit(motion.turn != 0.0 && glm::length(motion.by) == 0.0 ? tr("Turn") : tr("Move"));
             world.set_step_prefix({});
             std::vector<json5::Value> places;
             for (const auto& m : moved_)
                 if (const auto* object = world.find(m.key)) {
                     auto place = objects_common::place_value(object->transform().position);
                     mcp::set_member(place, "id", mcp::number_value(static_cast<double>(m.key.id)));
                     places.push_back(std::move(place));
                 }
             reply(mcp::text_result(json5::write(mcp::object_value({{"joints_parted", mcp::number_value(static_cast<double>(ends.parted))},
                                                        {"joints_made", mcp::number_value(static_cast<double>(ends.joined))},
                                                        {"turned", mcp::number_value(done.turn / degrees)},
                                                        {"moved", mcp::array_value({mcp::number_value(done.by.x), mcp::number_value(done.by.y),
                                                                                    mcp::number_value(done.by.z)})},
                                                        {"objects", mcp::array_value(std::move(places))}}),
                                                        {.strict = true})));
         }});
}

} // namespace openrts::editor
