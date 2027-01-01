// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "track_map_window.hpp"

#include "track_built.hpp"
#include "track_issues.hpp"
#include "track_object_tools.hpp"
#include "track_tools.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <limits>

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>

namespace openrts::editor {

namespace json5 = core::json5;
using ui::tr;
using ui::trf;

namespace {

constexpr double tile_size = formats::route_tile_size;
// The track settled this long after a change before the map is made again.
constexpr auto settle = std::chrono::milliseconds(400);

[[nodiscard]] double number_of(const json5::Value* value, const double otherwise) {
    return value && value->is_number() ? value->number : otherwise;
}

// A route point (metres) as the map's (its tile and the place in it).
[[nodiscard]] simulation::TrackPoint track_point(const glm::dvec3& p) {
    simulation::TrackPoint out;
    out.tile_x = static_cast<std::int32_t>(std::floor((p.x + tile_size * 0.5) / tile_size));
    out.tile_z = static_cast<std::int32_t>(std::floor((p.z + tile_size * 0.5) / tile_size));
    out.x = p.x - out.tile_x * tile_size;
    out.y = p.y;
    out.z = p.z - out.tile_z * tile_size;
    return out;
}

[[nodiscard]] glm::dvec3 route_point(const simulation::TrackPoint& p) {
    return {p.tile_x * tile_size + p.x, p.y, p.tile_z * tile_size + p.z};
}

} // namespace

TrackMapWindow::TrackMapWindow() = default;
TrackMapWindow::~TrackMapWindow() = default;

std::optional<glm::dvec3> TrackMapWindow::camera_eye() const {
    if (!frame_ || !frame_->frame || !frame_->frame->edit_camera.valid) return std::nullopt;
    const auto& c = frame_->frame->edit_camera;
    return glm::dvec3{c.origin.tile_x * tile_size + c.origin.x + c.eye.x, c.origin.y + c.eye.y, c.origin.tile_z * tile_size + c.origin.z + c.eye.z};
}

void TrackMapWindow::update(const TrackFrame& frame, TrackBuilt& built, TrackIssues& issues) {
    frame_ = &frame;
    built_ = &built;
    issues_ = &issues;
    const bool active = frame.world && frame.world->active() && frame.project;
    const std::string key = active ? core::path_text(frame.project->root) : std::string();
    if (key != attached_) {
        attached_ = key;
        map_.reset();
        network_.reset();
        spans_.clear();
        generation_ = ~0ull;
        placed_ = false;
    }
    if (!open_ || !active) return;
    // Made again once the track settles (the old map shown meanwhile).
    const auto now = std::chrono::steady_clock::now();
    const auto revision = frame.world->track_revision();
    if (revision != seen_revision_) {
        seen_revision_ = revision;
        changed_at_ = now;
    }
    if (map_ && (frame.world->stepping() || now - changed_at_ < settle)) return;
    refresh();
}

void TrackMapWindow::refresh() {
    auto network = built_->network(*frame_);
    if (built_->generation() == generation_ && (map_ || !network)) return;
    generation_ = built_->generation();
    if (!network) {
        map_.reset();
        network_.reset();
        spans_.clear();
        return;
    }
    // The view kept.
    const bool had = map_ != nullptr;
    const double cx = had ? map_->centre_x() : 0.0, cz = had ? map_->centre_z() : 0.0, scale = had ? map_->scale() : 0.25;
    network_ = std::move(network);
    map_ = std::make_unique<trackmap::TrackMap>(*network_, formats::RoutePosition{});
    map_->layers.signals = false;
    map_->layers.signal_names = false;
    map_->layers.retarders = false;
    if (const auto* built = built_->get(*frame_)) {
        spans_ = built->spans;
        stats_ = built->stats;
    }
    took_ms_ = built_->took_ms();
    letters_.clear();
    if (const auto* scene = frame_->world->scene(SceneKey::track_scene())) {
        const auto original = built_->signal_units(*frame_);
        for (const auto* object : scene->ordered()) {
            const auto* signal = object->get<track::TrackSignal>();
            if (!signal || object->parent()) continue;
            if (auto text = signal_letters(*signal, original.get()); !text.empty())
                letters_.push_back({object->transform().position.x, object->transform().position.z, std::move(text)});
        }
    }
    if (had) {
        map_->centre(cx, cz);
        map_->set_scale(scale);
    } else if (pending_centre_) {
        map_->centre(pending_centre_->first, pending_centre_->second);
        map_->set_scale(1.0);
        pending_centre_.reset();
        placed_ = true;
    } else if (const auto eye = camera_eye()) {
        map_->centre(eye->x, eye->z);
        placed_ = true;
    }
}

std::optional<TrackMapWindow::Found> TrackMapWindow::object_at(const double x, const double z, const double reach) {
    if (!frame_ || !built_) return std::nullopt;
    const auto network = built_->network(*frame_);
    const auto* built = built_->get(*frame_);
    if (!network || !built) return std::nullopt;
    std::optional<Found> best;
    const track::TrackSpan* best_span = nullptr;
    const auto consider = [&](const track::TrackSpan& span, const double offset, const simulation::TrackPoint& p) {
        const auto at = route_point(p);
        const double d = std::hypot(at.x - x, at.z - z);
        if (d > reach || (best && d >= best->distance)) return;
        best = Found{span.object, span.node, offset, d, at};
        best_span = &span;
    };
    // Every 2 m along the track, then within 5 cm about the nearest.
    for (const auto& span : built->spans) {
        if (span.end <= span.start) {
            if (const auto p = network->node_position(span.node)) consider(span, 0.0, *p);
            continue;
        }
        const int steps = (std::max)(1, static_cast<int>(std::ceil((span.end - span.start) / 2.0)));
        for (int i = 0; i <= steps; ++i) {
            const double s = span.start + (span.end - span.start) * i / steps;
            if (const auto p = network->point(span.node, s)) consider(span, s, *p);
        }
    }
    if (best && best_span && best_span->end > best_span->start) {
        const auto span = *best_span;
        const double from = (std::max)(span.start, best->offset - 2.0), to = (std::min)(span.end, best->offset + 2.0);
        for (double s = from; s <= to + 1e-9; s += 0.05)
            if (const auto p = network->point(span.node, s)) consider(span, s, *p);
    }
    return best;
}

// Close enough to tell them apart; none over another.
void TrackMapWindow::draw_letters(ImDrawList* draw) const {
    if (map_->scale() < 0.25) return;
    const bool words = map_->scale() >= 0.6; // nearer dots than a word: the dots alone
    const ImVec2 from = draw->GetClipRectMin(), to = draw->GetClipRectMax();
    std::vector<ImVec4> taken;
    for (const auto& letter : letters_) {
        const auto at = map_->screen(letter.x, letter.z);
        if (at.x < from.x || at.y < from.y || at.x > to.x || at.y > to.y) continue;
        draw->AddCircleFilled(at, 2.5f, IM_COL32(150, 215, 255, 255));
        if (!words) continue;
        const ImVec2 size = ImGui::CalcTextSize(letter.text.c_str());
        const ImVec4 box{at.x + 5.0f, at.y - size.y * 0.5f, at.x + 5.0f + size.x, at.y + size.y * 0.5f};
        if (std::any_of(taken.begin(), taken.end(), [&](const ImVec4& o) { return box.x < o.z && o.x < box.z && box.y < o.w && o.y < box.w; })) continue;
        taken.push_back(box);
        draw->AddText({box.x + 1.0f, box.y + 1.0f}, IM_COL32(0, 0, 0, 200), letter.text.c_str());
        draw->AddText({box.x, box.y}, IM_COL32(210, 235, 255, 255), letter.text.c_str());
    }
}

void TrackMapWindow::choose(const scene::ObjectId object, const glm::dvec3& at) {
    if (!issues_) return;
    // As the Problems window goes to an issue: the object chosen, the
    // camera over it.
    track::TrackIssue there;
    there.position = at;
    there.objects = {object};
    issues_->go_to(there);
}

void TrackMapWindow::draw_window() {
    if (!open_) return;
    ui::dockable_next_window();
    ImGui::SetNextWindowSize({720.0f, 520.0f}, ImGuiCond_FirstUseEver);
    const std::string title = std::string(tr("Track map")) + "###editor_track_map";
    if (!ImGui::Begin(title.c_str(), &open_)) {
        ImGui::End();
        return;
    }
    if (!frame_ || !frame_->world || !frame_->world->active()) {
        ui::wrapped_hint(tr("The track map shows the open project's track on its built route (the Edit tab)."));
        ImGui::End();
        return;
    }
    if (!map_) {
        if (!built_->error().empty()) ui::wrapped_text(trf("The track not built: %s", built_->error().c_str()).c_str());
        else ui::wrapped_text(tr("Building the track map..."));
        ImGui::End();
        return;
    }
    // The build the map shows (made again once the track settles).
    ui::wrapped_text(trf("The track scene as the build makes it: %zu track nodes, %zu junctions, %zu ends (built in %.0f ms).",
                         stats_.vector_nodes, stats_.junctions, stats_.ends, took_ms_)
                         .c_str());
    if (ImGui::Button(tr("To the camera")))
        if (const auto eye = camera_eye()) map_->centre(eye->x, eye->z);
    ui::same_line_for(tr("The whole track"));
    if (ImGui::Button(tr("The whole track"))) {
        std::vector<simulation::TrackPoint> points;
        for (const auto& span : spans_) {
            if (span.end <= span.start) continue;
            if (const auto p = network_->point(span.node, span.start)) points.push_back(*p);
            if (const auto p = network_->point(span.node, span.end)) points.push_back(*p);
        }
        map_->set_scale(1e-6);
        map_->fit(points, 1.5);
    }
    ui::wrapped_hint(tr("A click chooses the object there. Red rings: errors, yellow: warnings."));

    // The chosen track objects over the track.
    map_->lines.clear();
    map_->marks.clear();
    for (const auto& key : frame_->world->choice()) {
        if (!key.scene.track) continue;
        for (const auto& span : spans_) {
            if (span.object != key.id) continue;
            if (span.end <= span.start) {
                if (const auto p = network_->node_position(span.node))
                    map_->marks.push_back({.at = *p, .colour = IM_COL32(255, 220, 0, 255), .radius = 8.0f});
                continue;
            }
            map_->lines.push_back({.points = map_->along(span.node, span.start, span.end), .colour = IM_COL32(255, 220, 0, 230), .width = 6.0f, .over = true});
        }
    }
    // The problems shown (rings).
    if (issues_) {
        std::size_t drawn = 0;
        for (const auto* issue : issues_->issues()) {
            if (!issues_->kind_shown(issue->kind) || ++drawn > 3000) continue;
            const bool warning = track::track_issue_warning(issue->kind);
            map_->marks.push_back({.at = track_point(issue->position),
                                   .colour = warning ? IM_COL32(255, 190, 40, 230) : IM_COL32(255, 60, 50, 255),
                                   .radius = warning ? 5.0f : 7.0f,
                                   .ring = true});
        }
    }
    // The Edit camera: a triangle along its heading.
    const auto eye = camera_eye();
    double heading = 0.0;
    if (frame_->frame && frame_->frame->edit_camera.valid) {
        const glm::vec3 forward = glm::normalize(glm::vec3{-glm::inverse(frame_->frame->edit_camera.view)[2]});
        if (std::hypot(forward.x, forward.z) > 1e-3) heading = std::atan2(forward.x, forward.z);
    }
    map_->overlay = [this, eye, heading](ImDrawList* draw) {
        draw_letters(draw);
        if (!eye) return;
        const auto at = map_->screen(eye->x, eye->z);
        const ImVec2 ahead{static_cast<float>(std::sin(heading)), static_cast<float>(-std::cos(heading))};
        const ImVec2 side{-ahead.y, ahead.x};
        constexpr float size = 12.0f;
        const ImVec2 tip{at.x + ahead.x * size, at.y + ahead.y * size};
        const ImVec2 left{at.x - ahead.x * size * 0.6f + side.x * size * 0.6f, at.y - ahead.y * size * 0.6f + side.y * size * 0.6f};
        const ImVec2 right{at.x - ahead.x * size * 0.6f - side.x * size * 0.6f, at.y - ahead.y * size * 0.6f - side.y * size * 0.6f};
        draw->AddTriangleFilled(tip, left, right, IM_COL32(60, 160, 255, 255));
        draw->AddTriangle(tip, left, right, IM_COL32(255, 255, 255, 255), 1.5f);
    };
    const auto f = map_->draw(nullptr);
    if (f.left_click) {
        const auto& pick = *f.left_click;
        std::optional<std::pair<scene::ObjectId, glm::dvec3>> hit;
        if (pick.kind == trackmap::PickKind::junction) {
            for (const auto& span : spans_)
                if (span.node == pick.junction && span.end <= span.start)
                    if (const auto p = network_->node_position(span.node)) hit = std::pair{span.object, route_point(*p)};
        } else if (pick.kind == trackmap::PickKind::track) {
            for (const auto& span : spans_)
                if (span.node == pick.location.node && pick.location.offset >= span.start - 1e-6 && pick.location.offset <= span.end + 1e-6)
                    if (const auto p = network_->point(span.node, pick.location.offset)) {
                        hit = std::pair{span.object, route_point(*p)};
                        break;
                    }
        }
        if (hit) choose(hit->first, hit->second);
    }
    ImGui::End();
}

void TrackMapWindow::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    endpoint.add_tool({
        .name = "track_map",
        .title = "The track map",
        .description = "The Track map (docs/editor.md stage 4, part 7): the track scene built as the build would (its track nodes, "
                       "junctions, ends, the time it took, or why not), and the track object nearest a route place within reach metres "
                       "(default 10): its id, the node and the distance along it. open: the window shown; choose: that object chosen and "
                       "the camera taken there.",
        .input_schema = object_schema({{"at", mcp::object_value({{"type", mcp::string_value("object")},
                                                                 {"description", mcp::string_value("A route place {tile_x, tile_z, x, z}.")}})},
                                       {"reach", typed_schema("number", "Metres (default 10).")},
                                       {"open", typed_schema("boolean", "Show the window.")},
                                       {"choose", typed_schema("boolean", "Choose the object found and take the camera there.")}}),
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!frame_ || !frame_->world || !frame_->world->active() || !built_)
                    return reply(mcp::text_result("the live world is off: open the project whose built route the game shows", true));
                if (const auto* o = args.find("open"); o && o->is_boolean() && o->boolean) open_ = true;
                const auto* built = built_->get(*frame_);
                std::vector<std::pair<std::string, json5::Value>> out;
                if (!built) {
                    out.emplace_back("error", mcp::string_value(built_->error()));
                } else {
                    out.emplace_back("vector_nodes", mcp::number_value(static_cast<double>(built->stats.vector_nodes)));
                    out.emplace_back("junctions", mcp::number_value(static_cast<double>(built->stats.junctions)));
                    out.emplace_back("ends", mcp::number_value(static_cast<double>(built->stats.ends)));
                    out.emplace_back("took_ms", mcp::number_value(built_->took_ms()));
                    const auto network = built_->network(*frame_);
                    out.emplace_back("network_issues", mcp::number_value(network ? static_cast<double>(network->issues().size()) : -1.0));
                }
                if (const auto* at = args.find("at"); at && at->is_object()) {
                    const double x = number_of(at->find("tile_x"), 0.0) * tile_size + number_of(at->find("x"), 0.0);
                    const double z = number_of(at->find("tile_z"), 0.0) * tile_size + number_of(at->find("z"), 0.0);
                    const auto found = object_at(x, z, std::clamp(number_of(args.find("reach"), 10.0), 0.1, 2000.0));
                    if (!found) {
                        out.emplace_back("found", mcp::null_value());
                    } else {
                        const auto* object = frame_->world->find({SceneKey::track_scene(), found->object});
                        out.emplace_back("found", mcp::object_value({{"id", mcp::number_value(static_cast<double>(found->object))},
                                                                     {"name", mcp::string_value(object ? object->name : std::string())},
                                                                     {"node", mcp::number_value(found->node)},
                                                                     {"offset", mcp::number_value(found->offset)},
                                                                     {"distance", mcp::number_value(found->distance)}}));
                        if (const auto* c = args.find("choose"); c && c->is_boolean() && c->boolean) {
                            choose(found->object, found->at);
                            if (map_) map_->centre(found->at.x, found->at.z);
                            else pending_centre_ = std::pair{found->at.x, found->at.z};
                        }
                    }
                }
                reply(mcp::text_result(json5::write(mcp::object_value(std::move(out)), {.strict = true})));
            },
    });
}

} // namespace openrts::editor
