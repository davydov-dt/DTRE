// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "track_ground_tools.hpp"

#include "track_object_common.hpp"
#include "track_object_tools.hpp"

#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/train_paths.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <utility>

namespace openrts::editor {

namespace {

using namespace objects_common;
namespace look = ui::look;
using ui::tr;
using ui::trf;

constexpr double line_step = 4.0;     // m between a line's points
constexpr double by_track = 4.0;      // m from the axis: what stands this near is the track's own
constexpr double looked_within = 12.0; // m from the axis: an object's place, for its box to be asked
constexpr double low_thing = 3.0;     // m over the track's base: a platform is lower, a mast is not
constexpr ImU32 colour_fill = IM_COL32(255, 180, 90, 235);
constexpr ImU32 colour_cut = IM_COL32(110, 195, 255, 235);
constexpr ImU32 colour_edge = IM_COL32(255, 255, 255, 190);

[[nodiscard]] bool is_track(const scene::Object& object) {
    return object.get<track::TrackPiece>() || object.get<track::TrackAlignment>() || object.get<track::TrackFormula>();
}

[[nodiscard]] ImVec4 as_vec(const ImU32 colour) { return ImGui::ColorConvertU32ToFloat4(colour); }

// A form's row with a number.
bool metres_row(const char* label, const char* id, double& value, const double step, const double low, const double high, const char* format) {
    look::form_row(label);
    const bool changed = ImGui::InputDouble(id, &value, step, step * 4.0, format);
    value = std::clamp(value, low, high);
    return changed;
}

// A stretch of a line given by its points: from..to metres along it.
[[nodiscard]] std::vector<glm::dvec3> stretch(const std::vector<glm::dvec3>& points, const double from, const double to) {
    std::vector<glm::dvec3> out;
    double along = 0.0;
    for (std::size_t i = 0; i + 1 < points.size(); ++i) {
        const double length = glm::length(points[i + 1] - points[i]);
        const double a = (std::max)(from - along, 0.0), b = (std::min)(to - along, length);
        if (length > 0.0 && b > a) {
            if (out.empty()) out.push_back(points[i] + (points[i + 1] - points[i]) * (a / length));
            out.push_back(points[i] + (points[i + 1] - points[i]) * (b / length));
        }
        along += length;
    }
    return out;
}

[[nodiscard]] double length_of(const std::vector<glm::dvec3>& points) {
    double length = 0.0;
    for (std::size_t i = 0; i + 1 < points.size(); ++i) length += glm::length(points[i + 1] - points[i]);
    return length;
}

} // namespace

void TrackGroundTools::update(const TrackFrame& frame) {
    frame_ = frame;
    was_shown_ = std::exchange(shown_, false);
    const void* route = frame.frame ? frame.frame->route_content.get() : nullptr;
    if (route != boxes_route_) {
        boxes_route_ = route;
        boxes_.clear();
        preview_.reset();
    }
}

TrackGroundTools::Asked TrackGroundTools::chosen() const {
    Asked asked;
    auto* world = frame_.world;
    if (!world || !world->active()) return asked;
    for (const auto& key : world->choice()) {
        if (!key.scene.track) continue;
        const auto* object = world->find(key);
        if (object && (is_track(*object) || object->get<track::TrackTrainPath>())) asked.objects.push_back(key);
    }
    return asked;
}

// ---- What it works on -----------------------------------------------------

TrackGroundTools::Found TrackGroundTools::find(const Asked& asked, const TrackGroundSettings& given) {
    Found found;
    auto* world = frame_.world;
    auto* scene = world && world->active() ? world->scene(SceneKey::track_scene()) : nullptr;
    if (!scene) {
        found.error = tr("the live world is off: open the project whose built route the game shows");
        return found;
    }
    const auto index = track::index_track_paths(*scene, world->track_pieces());
    const auto points_of = [](const track::TrackPathLine& line, const double from, const double to) {
        std::vector<glm::dvec3> points;
        const double a = std::clamp(from, 0.0, line.length), b = to > 0.0 ? std::clamp(to, 0.0, line.length) : line.length;
        if (b - a < 0.01) return points;
        const int parts = (std::max)(1, static_cast<int>(std::ceil((b - a) / line_step)));
        for (int i = 0; i <= parts; ++i) points.push_back(line.pose(a + (b - a) * i / parts).position);
        return points;
    };
    const bool one = asked.objects.size() == 1;
    const double from = one ? (std::max)(asked.from, 0.0) : 0.0, to = one ? asked.to : 0.0;
    if (one && to > 0.0 && to <= from) {
        found.error = tr("the stretch ends before it starts");
        return found;
    }
    for (const auto& key : asked.objects) {
        const auto* object = scene->find(key.id);
        if (!object) continue;
        std::size_t made = 0;
        if (object->get<track::TrackTrainPath>()) {
            const auto finder = track_.built().path_finder(frame_);
            const auto* way = finder ? objects_.train_paths().way(key) : nullptr;
            if (!way || !way->ok()) {
                found.error = trf("%s has no way on the track", object->name.c_str());
                return found;
            }
            double along = 0.0;
            for (auto& run : finder->line(*way, line_step)) {
                const double length = length_of(run);
                auto points = stretch(run, from - along, to > 0.0 ? to - along : length + 1.0);
                along += length;
                if (points.size() < 2) continue;
                found.lines.push_back({std::move(points)});
                ++made;
            }
        } else {
            for (const auto& entry : index.entries) {
                if (entry.track != key.id) continue;
                auto points = points_of(entry.line, from, to);
                if (points.size() < 2) continue;
                found.lines.push_back({std::move(points)});
                ++made;
            }
        }
        if (made) ++found.pieces;
    }
    if (found.lines.empty()) {
        found.error = tr("no track chosen");
        return found;
    }
    for (const auto& line : found.lines) found.length += length_of(line.points);

    // The tracks beside: what is not on the same rails.
    const double reach = given.width * 0.5 + given.slope * given.deepest + 4.0;
    const TrackGroundReach near(found.lines, (std::max)(reach, looked_within + 1.0));
    for (const auto& entry : index.entries) {
        const auto points = points_of(entry.line, 0.0, 0.0);
        std::vector<glm::dvec3> run;
        const auto end_run = [&] {
            if (run.size() >= 2) found.lines.push_back({std::move(run), false});
            run.clear();
        };
        for (const auto& p : points) {
            const auto place = near.nearest({p.x, p.z});
            if (place.distance > reach || (place.distance < 0.3 && std::abs(place.height - p.y) < 0.5)) end_run();
            else run.push_back(p);
        }
        end_run();
    }
    objects_by_track(found, near);
    const SampleReader ground = [this](const std::int64_t column, const std::int64_t row) { return terrain_.tiles().sample(column, row); };
    found.ground = ground_to_track(found.lines, found.boxes, given, ground);
    if (found.ground.length <= 0.0) {
        if (found.ground.left > 0.0) found.error = tr("the track is too far from the ground everywhere: a bridge's or a tunnel's");
        else found.error = tr("no ground under the track");
    }
    return found;
}

std::optional<std::pair<glm::vec3, glm::vec3>> TrackGroundTools::model_box(const scene::Object& object, const std::string& file) {
    const auto [at, fresh] = boxes_.try_emplace(lower(file));
    if (!fresh) return at->second;
    // As the game drew it, else out of its file.
    if (const auto* link = object.get<scene::MstsLink>(); link && frame_.bridge && frame_.bridge->model_box)
        at->second = frame_.bridge->model_box({link->tile_x, link->tile_z, link->uid});
    const auto vfs = !at->second && frame_.bridge && frame_.bridge->vfs ? frame_.bridge->vfs() : nullptr;
    if (vfs && frame_.frame && frame_.frame->route_content) {
        const auto& route = frame_.frame->route_content->route();
        for (const auto& path : {route.resolve("SHAPES/" + file), core::VirtualPath::parse("GLOBAL/SHAPES/" + file), route.resolve(file)}) {
            if (!path || !assets::exists(*vfs, *path)) continue;
            const auto loaded = assets::load_msts_shape(*vfs, *path);
            if (loaded.model.ok() && loaded.model.bounds_low[0] <= loaded.model.bounds_high[0]) {
                const auto& low = loaded.model.bounds_low;
                const auto& high = loaded.model.bounds_high;
                at->second = std::pair{glm::vec3{low[0], low[1], low[2]}, glm::vec3{high[0], high[1], high[2]}};
            }
            break;
        }
    }
    return at->second;
}

void TrackGroundTools::objects_by_track(Found& found, const TrackGroundReach& near) {
    auto& world = *frame_.world;
    const auto& area = near.area();
    if (area.empty) return;
    const auto tile_of = [](const double metres) { return static_cast<std::int32_t>(std::floor((metres + tile_size * 0.5) / tile_size)); };
    for (const auto& scene_key : world.scenes()) {
        if (!scene_key.track
            && (scene_key.route || scene_key.tile_x < tile_of(area.low.x) - 1 || scene_key.tile_x > tile_of(area.high.x) + 1
                || scene_key.tile_z < tile_of(area.low.y) - 1 || scene_key.tile_z > tile_of(area.high.y) + 1))
            continue;
        auto* scene = world.scene(scene_key);
        if (!scene) continue;
        for (const auto* object : scene->ordered()) {
            if (is_track(*object) || object->get<track::TrackTrainPath>()) continue;
            if (const auto* msts = object->get<assets::MstsObject>();
                msts && (msts->kind == formats::WorldObjectKind::track || msts->kind == formats::WorldObjectKind::dynamic_track))
                continue;
            const auto key = World::key_of(scene_key, *object);
            const auto pose = world.route_pose(key);
            if (!pose) continue;
            const glm::dvec2 at{pose->tile_x * tile_size + pose->position.x, pose->tile_z * tile_size + pose->position.z};
            const auto place = near.nearest(at);
            if (place.distance > looked_within) continue;
            if (place.distance <= by_track) found.kept.insert(key);
            const auto* model = object->get<scene::Model>();
            if (!model || model->file.path.empty()) continue;
            const auto box = model_box(*object, model->file.path);
            if (!box) continue;
            const auto rotation = glm::dquat(pose->rotation);
            const auto low = glm::dvec3(box->first * pose->scale), high = glm::dvec3(box->second * pose->scale);
            const auto centre = rotation * ((low + high) * 0.5);
            const auto forward = rotation * glm::dvec3(0.0, 0.0, 1.0);
            const double flat = std::hypot(forward.x, forward.z);
            if (flat < 0.5) continue; // on its end
            TrackGroundBox plan{.centre = {at.x + centre.x, at.y + centre.z},
                                .along = {forward.x / flat, forward.z / flat},
                                .half_length = std::abs(high.z - low.z) * 0.5,
                                .half_width = std::abs(high.x - low.x) * 0.5,
                                .top = pose->position.y + (std::max)(low.y, high.y)};
            const bool crossing = object->get<track::TrackLevelCrossing>() || object->get<assets::MstsLevelCrossing>();
            const auto beside = near.nearest(plan.centre);
            const double height = beside.distance < 1e9 ? beside.height : place.height;
            // A crossing's road is at the rails, whatever stands by it.
            if (crossing) plan.top = height + 0.35;
            if (plan.top > height + low_thing || plan.top < height - 0.5) continue;
            if (plan.half_length > 500.0 || plan.half_width > 40.0 || (plan.half_length > 40.0 && plan.half_width > 20.0)) continue;
            found.boxes.push_back(plan);
            found.kept.insert(key);
        }
    }
}

StrokeResult TrackGroundTools::apply(const Found& found, const bool keep_objects, const std::string& step) {
    StrokeResult result;
    if (!found.error.empty()) {
        result.error = found.error;
        return result;
    }
    if (found.ground.empty()) return result;
    return terrain_.put_ground(found.ground.samples, keep_objects,
                               [&found](const ObjectKey& key, const RoutePoint&) { return found.kept.contains(key); }, step);
}

// ---- The window, the picture ----------------------------------------------

const TrackGroundTools::Found& TrackGroundTools::preview() {
    auto asked = chosen();
    asked.from = from_;
    asked.to = to_;
    const auto* world = frame_.world;
    const std::array revision{world ? world->revision() : 0, world ? world->track_revision() : 0, terrain_.tiles().edits()};
    const bool same = preview_ && preview_revision_ == revision && preview_asked_ == asked && preview_settings_.width == settings.width
        && preview_settings_.slope == settings.slope && preview_settings_.below == settings.below;
    // (Not in the middle of a gesture: the last one stays till it ends.)
    if (same || (preview_ && world && world->stepping())) return *preview_;
    preview_ = asked.objects.empty() ? Found{} : find(asked, settings);
    preview_revision_ = revision;
    preview_asked_ = std::move(asked);
    preview_settings_ = settings;
    return *preview_;
}

void TrackGroundTools::draw_ui() {
    ImGui::SetNextItemOpen(open_, ImGuiCond_Once); // as it was left the last time
    open_ = ImGui::CollapsingHeader(tr("The ground to the track"));
    if (!open_) return;
    if (!frame_.world || !frame_.world->active()) return;
    shown_ = true;
    look::begin_form("##bed", 0.55f);
    metres_row(tr("Bed's width, m"), "##bed_width", settings.width, 0.5, 3.0, 60.0, "%.1f");
    metres_row(tr("Slopes, 1 to"), "##bed_slope", settings.slope, 0.25, 0.1, 10.0, "%.2f");
    look::end_form();
    if (ImGui::TreeNode((std::string(tr("More")) + "###ground_more").c_str())) {
        look::begin_form("##bed_more", 0.55f);
        metres_row(tr("Bed under the track, m"), "##bed_below", settings.below, 0.05, -1.0, 5.0, "%.2f");
        if (chosen().objects.size() == 1) {
            metres_row(tr("Along it from, m"), "##bed_from", from_, 50.0, 0.0, 1e6, "%.0f");
            metres_row(tr("to, m (0: its end)"), "##bed_to", to_, 50.0, 0.0, 1e6, "%.0f");
        } else {
            from_ = to_ = 0.0;
        }
        look::end_form();
        ImGui::TreePop();
    }
    const auto& found = preview();
    if (found.lines.empty()) {
        ui::wrapped_hint(found.error.empty() ? tr("Choose track in the picture (Q) or a train path.") : found.error.c_str());
    } else {
        ui::wrapped_text(trf("Chosen: %zu, %.0f m of track.", found.pieces, found.length).c_str());
        const auto& g = found.ground;
        const auto coloured = [](const ImU32 colour, const std::string& text) {
            ImGui::PushStyleColor(ImGuiCol_Text, as_vec(colour));
            ui::wrapped_text(text.c_str());
            ImGui::PopStyleColor();
        };
        if (!found.error.empty()) {
            ui::wrapped_hint(found.error.c_str());
        } else if (g.empty()) {
            ui::wrapped_hint(tr("The ground is at the track already."));
        } else {
            if (g.fill >= 1.0) coloured(colour_fill, trf("Embankment: %.0f m³, up to %.1f m high.", g.fill, (std::max)(g.highest, 0.0)));
            if (g.cut >= 1.0) coloured(colour_cut, trf("Cutting: %.0f m³, up to %.1f m deep.", g.cut, (std::max)(g.deepest, 0.0)));
        }
        if (g.left >= 1.0) ui::wrapped_hint(trf("Left for a bridge or a tunnel: %.0f m.", g.left).c_str());
        if (g.no_ground >= 1.0) ui::wrapped_hint(trf("No ground there: %.0f m.", g.no_ground).c_str());
        if (look::button(look::Icon::terrain, tr("Bring the ground to the track"), {.primary = true, .enabled = found.error.empty() && !g.empty()})) {
            const auto result = apply(found, terrain_.keep_objects, tr("The ground to the track"));
            if (!result.error.empty()) result_ = result.error;
            else if (result.objects_moved > 0) result_ = trf("Done. Objects moved with the ground: %zu.", result.objects_moved);
            else result_ = tr("Done.");
        }
    }
    if (!result_.empty()) ui::wrapped_hint(result_.c_str());
}

void TrackGroundTools::draw_in_picture(const ImVec2 pos, const ImVec2 size) {
    if (!was_shown_ || frame_.tab != Tab::edit || !frame_.world || !frame_.world->active()) return;
    const auto& found = preview();
    const auto& sections = found.ground.sections;
    if (sections.empty() || !frame_.frame || !frame_.frame->edit_camera.valid) return;
    auto* list = ImGui::GetWindowDrawList();
    const auto eye = route_metres(frame_.frame->edit_camera.origin) + glm::dvec3(frame_.frame->edit_camera.eye);
    constexpr double drawn = 1500.0; // m
    const auto screen = [&](const glm::dvec3& p) { return objects_.on_screen(p, pos, size); };
    const auto line = [&](const glm::dvec3& a, const glm::dvec3& b, const ImU32 colour, const float width) {
        const auto from = screen(a), to = screen(b);
        if (from && to) list->AddLine(*from, *to, colour, width);
    };
    for (std::size_t i = 0; i < sections.size(); ++i) {
        const auto& s = sections[i];
        if (glm::length(s.axis - eye) > drawn) continue;
        const TrackGroundSection* next = i + 1 < sections.size() && sections[i + 1].line == s.line && glm::length(sections[i + 1].axis - s.axis) < 15.0
            ? &sections[i + 1]
            : nullptr;
        for (int side = 0; side < 2; ++side) {
            const double rise = s.fill[side];
            const ImU32 colour = rise >= 0.0 ? colour_fill : colour_cut;
            if (next) {
                line(s.edge[side], next->edge[side], colour_edge, 1.5f);
                if (std::abs(rise) > 0.05 || std::abs(next->fill[side]) > 0.05) line(s.foot[side], next->foot[side], colour, 2.0f);
            }
            if (std::abs(rise) > 0.05) line(s.edge[side], s.foot[side], colour, 1.0f);
        }
    }
}

core::json5::Value TrackGroundTools::settings_json() const {
    return mcp::object_value({{"width", mcp::number_value(settings.width)},
                              {"slope", mcp::number_value(settings.slope)},
                              {"below", mcp::number_value(settings.below)},
                              {"open", mcp::boolean_value(open_)}});
}

void TrackGroundTools::load_settings(const core::json5::Value& value) {
    if (!value.is_object()) return;
    settings.width = std::clamp(number_of(value.find("width"), settings.width), 3.0, 60.0);
    settings.slope = std::clamp(number_of(value.find("slope"), settings.slope), 0.1, 10.0);
    settings.below = std::clamp(number_of(value.find("below"), settings.below), -1.0, 5.0);
    open_ = bool_of(value.find("open"), open_);
}

// ---- MCP -------------------------------------------------------------------

void TrackGroundTools::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    endpoint.add_tool({
        .name = "terrain_to_track",
        .title = "The ground to the track",
        .description = "Brings the ground to the track (docs/editor.md 3.3): an embankment where it lies over the ground, a cutting where it "
                       "lies in it, one step of the undo (\"MCP: ...\"). Works on objects (ids of the track scene: track, or a train path: its "
                       "way), else on the chosen ones; from, to: a stretch of one of them, metres along it. A bed `width` m wide lies `below` m "
                       "under the track's base, its slopes 1 to `slope`. Platforms and level crossings beside the track widen the bed and are "
                       "not buried, tracks beside are neither buried nor undercut; the ground more than 12 m off the track is left (a bridge, "
                       "a tunnel: left_m). keep_objects (default true): objects standing on the ground move with it, those by the track stay. "
                       "dry_run: only told. Answers length_m, fill_m3, cut_m3, highest_m, deepest_m, samples.",
        .input_schema = object_schema({{"objects", typed_schema("array", "Ids of track objects or train paths (default: the chosen ones).")},
                                       {"from", typed_schema("number", "Metres along the one object (default 0).")},
                                       {"to", typed_schema("number", "Metres along it (default: its end).")},
                                       {"width", typed_schema("number", "The bed's width, m (default: the window's, 7.5).")},
                                       {"slope", typed_schema("number", "Metres out for each metre of height (default: the window's, 1.5).")},
                                       {"below", typed_schema("number", "The bed under the track's base, m (default: the window's, 0.05).")},
                                       {"keep_objects", typed_schema("boolean", "Objects on the ground move with it (default true).")},
                                       {"dry_run", typed_schema("boolean", "Nothing is changed.")}}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                auto* world = frame_.world;
                if (!world || !world->active())
                    return reply(mcp::text_result("the live world is off: open the project whose built route the game shows", true));
                if (world->stepping()) return reply(mcp::text_result("a gesture is under way in the editor: try again", true));
                Asked asked;
                if (const auto* ids = args.find("objects"); ids && ids->is_array()) {
                    for (const auto& id : ids->items) {
                        const ObjectKey key{SceneKey::track_scene(), id.is_number() ? static_cast<scene::ObjectId>(id.number) : scene::ObjectId{0}};
                        const auto* object = world->find(key);
                        if (!object || !(is_track(*object) || object->get<track::TrackTrainPath>()))
                            return reply(mcp::text_result("objects: ids of the track scene's track or train paths", true));
                        asked.objects.push_back(key);
                    }
                } else {
                    asked = chosen();
                }
                asked.from = number_of(args.find("from"), 0.0);
                asked.to = number_of(args.find("to"), 0.0);
                auto with = settings;
                with.width = std::clamp(number_of(args.find("width"), with.width), 3.0, 60.0);
                with.slope = std::clamp(number_of(args.find("slope"), with.slope), 0.1, 10.0);
                with.below = std::clamp(number_of(args.find("below"), with.below), -1.0, 5.0);
                const auto found = find(asked, with);
                if (!found.error.empty()) return reply(mcp::text_result(found.error, true));
                const bool dry = bool_of(args.find("dry_run"), false);
                StrokeResult result;
                if (!dry) {
                    world->set_step_prefix("MCP: ");
                    result = apply(found, bool_of(args.find("keep_objects"), true), tr("The ground to the track"));
                    world->set_step_prefix({});
                    if (!result.error.empty()) return reply(mcp::text_result(result.error, true));
                }
                const auto& g = found.ground;
                reply(mcp::text_result(json5::write(mcp::object_value({{"changed", mcp::boolean_value(result.changed)},
                                                                       {"length_m", mcp::number_value(g.length)},
                                                                       {"left_m", mcp::number_value(g.left)},
                                                                       {"no_ground_m", mcp::number_value(g.no_ground)},
                                                                       {"fill_m3", mcp::number_value(std::round(g.fill))},
                                                                       {"cut_m3", mcp::number_value(std::round(g.cut))},
                                                                       {"highest_m", mcp::number_value((std::max)(g.highest, 0.0))},
                                                                       {"deepest_m", mcp::number_value((std::max)(g.deepest, 0.0))},
                                                                       {"samples", mcp::number_value(static_cast<double>(g.samples.size()))},
                                                                       {"platforms_and_crossings", mcp::number_value(static_cast<double>(found.boxes.size()))},
                                                                       {"objects_moved", mcp::number_value(static_cast<double>(result.objects_moved))},
                                                                       {"objects_stayed", mcp::number_value(static_cast<double>(result.objects_fixed))}}),
                                                    {.strict = true})));
            },
    });
}

} // namespace openrts::editor
