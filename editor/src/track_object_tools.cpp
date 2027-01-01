// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "track_object_tools.hpp"
#include "track_object_common.hpp"

#include <openrts/assets/route_content.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/signal_script.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <tuple>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace openrts::editor {

namespace json5 = core::json5;
using ui::tr;
using ui::trf;
using namespace objects_common;

namespace {


[[nodiscard]] const char* kind_name(const formats::SignalSubObjectKind kind) {
    switch (kind) {
    case formats::SignalSubObjectKind::signal_head: return "a signal head";
    case formats::SignalSubObjectKind::decor: return "a decoration";
    case formats::SignalSubObjectKind::number_plate: return "a number plate";
    case formats::SignalSubObjectKind::gradient_plate: return "a gradient plate";
    case formats::SignalSubObjectKind::user: return "a user's (USERn)";
    case formats::SignalSubObjectKind::other: return "of another kind";
    }
    return "of another kind";
}

// The sigcfg.dat word for a sub-object's kind, for MCP.
[[nodiscard]] const char* kind_key(const formats::SignalSubObjectKind kind) {
    switch (kind) {
    case formats::SignalSubObjectKind::signal_head: return "signal_head";
    case formats::SignalSubObjectKind::decor: return "decor";
    case formats::SignalSubObjectKind::number_plate: return "number_plate";
    case formats::SignalSubObjectKind::gradient_plate: return "gradient_plate";
    case formats::SignalSubObjectKind::user: return "user";
    case formats::SignalSubObjectKind::other: return "other";
    }
    return "other";
}

} // namespace

TrackObjectTools::TrackObjectTools(TrackTools& track) : track_(track) {}

TrackObjectTools::~TrackObjectTools() {
    if (check_job_.valid()) check_job_.wait();
}

void TrackObjectTools::update(const TrackFrame& frame) {
    frame_ = frame;
    attach();
    // The tool left during a drag: the drag kept.
    if (dragging_ && frame_.tool != Tool::track_objects) end_drag(true);
    if (choosing_way_ && frame_.tool != Tool::track_objects) choosing_way_.reset();
    // A train path or a contact line chosen elsewhere (the hierarchy, the Problems list).
    if (const auto active = frame_.world ? frame_.world->active_choice() : std::nullopt; active != active_) {
        active_ = active;
        const auto* object = active && active->scene.track ? frame_.world->find(*active) : nullptr;
        if (object && track::is_train_path_object(*object)) placing = TrackPlacing::train_path;
        else if (object && track::is_catenary_object(*object)) placing = TrackPlacing::catenary;
    }
    if (frame_.tool != Tool::track_objects || placing != TrackPlacing::train_path) paths_.leave();
    if (frame_.tool != Tool::track_objects || placing != TrackPlacing::catenary) lines_.leave();
    if (check_job_.valid() && check_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) check_ = check_job_.get();
}

void TrackObjectTools::attach() {
    const bool active = frame_.world && frame_.world->active() && frame_.project;
    const std::string key = active ? core::path_text(frame_.project->root) : std::string();
    const void* route = active && frame_.frame ? frame_.frame->route_content.get() : nullptr;
    if (key == attached_ && route == attached_route_) return;
    attached_ = key;
    attached_route_ = route;
    if (!config_given_) config_.reset();
    config_error_.clear();
    index_ = {};
    index_revision_ = ~0ull;
    dragging_.reset();
    name_edit_.reset();
    choosing_way_.reset();
    paths_.forget();
    lines_.forget();
    if (check_job_.valid()) check_job_.wait();
    check_job_ = {};
    check_ = {};
}

void TrackObjectTools::set_signal_config(std::shared_ptr<const formats::SignalConfig> config) {
    config_ = std::move(config);
    config_given_ = config_ != nullptr;
}

std::shared_ptr<const formats::SignalConfig> TrackObjectTools::signal_config() {
    if (config_ || config_given_) return config_;
    if (!frame_.bridge || !frame_.bridge->vfs || !frame_.frame || !frame_.frame->route_content) return nullptr;
    const auto vfs = frame_.bridge->vfs();
    if (!vfs) return nullptr;
    auto config = formats::load_signal_config(*vfs, frame_.frame->route_content->route());
    if (!config.ok()) config_error_ = config.error;
    config_ = std::make_shared<const formats::SignalConfig>(std::move(config));
    return config_;
}

track::PieceSource TrackObjectTools::pieces() const { return frame_.world ? frame_.world->track_pieces() : nullptr; }

scene::Scene* TrackObjectTools::track_scene() const {
    return frame_.world && frame_.world->active() ? frame_.world->scene(SceneKey::track_scene()) : nullptr;
}

const track::TrackPathIndex& TrackObjectTools::index() {
    if (!frame_.world || frame_.world->track_revision() != index_revision_) {
        index_ = {};
        if (auto* s = track_scene()) index_ = track::index_track_paths(*s, pieces());
        index_revision_ = frame_.world ? frame_.world->track_revision() : ~0ull;
    }
    return index_;
}

std::optional<track::TrackPlaceFound> TrackObjectTools::track_place(const glm::dvec3& point, const double within) {
    return track::nearest_track_place(index(), point, within);
}

std::optional<SignalPlacing> TrackObjectTools::placing_at(const glm::dvec3& point, const double within, const scene::ObjectId only) {
    auto found = only ? std::optional<track::TrackPlaceFound>{} : track_place(point, within);
    if (only)
        for (const auto& place : track::track_places_within(index(), point, within))
            if (place.track == only) {
                found = place; // nearest first
                break;
            }
    if (!found) return std::nullopt;
    SignalPlacing placing;
    placing.at = *found;
    // The point's side of the path: the trains that see it on their `stand` side.
    const auto right = right_of(found->pose.heading);
    const bool on_right = (point.x - found->pose.position.x) * right.x + (point.z - found->pose.position.z) * right.z >= 0.0;
    placing.reversed = on_right != (stand == track::TrackSide::right);
    placing.side = stand;
    placing.sideways = sideways;
    return placing;
}

std::optional<ObjectKey> TrackObjectTools::place_signal(const std::string& shape_file, const SignalPlacing& placing, const std::string& name,
                                                        std::string& error, const std::string& letter) {
    auto* world = frame_.world;
    if (!world || !world->active() || !track_scene()) {
        error = "the live world is off: open the project whose built route the game shows";
        return std::nullopt;
    }
    const auto config = signal_config();
    const auto* shape = config ? config->find_shape(shape_file) : nullptr;
    if (!shape) {
        error = "no such signal shape in the route's sigcfg.dat: " + shape_file;
        return std::nullopt;
    }
    auto title = shape->file;
    if (const auto dot = title.rfind('.'); dot != std::string::npos) title.resize(dot);
    const auto key = world->make_object(SceneKey::track_scene(), name.empty() ? title : name);
    auto* object = key ? world->find(*key) : nullptr;
    if (!object) {
        error = "the track scene did not take a new object";
        world->cancel();
        return std::nullopt;
    }
    object->add<scene::Model>().file.path = shape->file;
    auto& a = object->add<track::TrackAttachment>();
    a.track = reflect::ObjectRef{placing.at.track};
    a.path = placing.at.path;
    a.distance = placing.at.distance;
    a.reversed = placing.reversed;
    a.side = placing.side;
    a.sideways = placing.sideways;
    auto& signal = object->add<track::TrackSignal>();
    for (const auto& sub : shape->sub_objects) {
        if (sub.index >= 32 || (sub.optional && !sub.default_on)) continue;
        signal.sub_objects |= 1u << sub.index;
        if (sub.kind == formats::SignalSubObjectKind::signal_head) signal.heads.push_back(new_head(sub, *object));
    }
    // Its own values from the start: no unit of the project's .rtsdb is its.
    signal.unit = {.name = formats::signal_unit_name(letter), .flags = 0u, .default_aspect = project::default_unit_aspect};
    if (std::any_of(signal.heads.begin(), signal.heads.end(), [](const track::SignalHead& h) { return h.backward; }))
        signal.unit_back = {.name = std::string(), .flags = 0u, .default_aspect = project::default_unit_aspect};
    track::follow_track(*object, pieces());
    world->changed(SceneKey::track_scene());
    world->commit(tr("Place a signal on the track"));
    const auto made = world->moved().contains(*key) ? world->moved().at(*key) : *key;
    world->choose(std::span(&made, 1));
    return made;
}

bool TrackObjectTools::edit_attachments(const std::span<const ObjectKey> keys, const std::function<void(track::TrackAttachment&)>& edit,
                                        const std::string& name) {
    auto* world = frame_.world;
    if (!world) return false;
    bool any = false;
    for (const auto& key : keys) {
        auto* object = world->find(key);
        auto* a = object ? object->get<track::TrackAttachment>() : nullptr;
        if (!a || !world->why_fixed(key).empty()) continue;
        world->touch(key);
        const auto side = a->side;
        edit(*a);
        track::follow_track(*object, pieces());
        // What is built on it goes to the other side with it.
        if (auto* body = object->get<track::TrackPlatformBody>(); body && a->side != side)
            body->side = body->side == track::PlatformSide::right ? track::PlatformSide::left : track::PlatformSide::right;
        // A generator: its side its posts', they made again in this step.
        if (auto* g = object->get<track::TrackChainage>()) {
            g->side = a->side;
            track::ChainageMade made;
            const auto error = fill_chainage(*object, made);
            if (!error.empty()) last_result_ = error;
        }
        world->changed(key.scene);
        any = true;
    }
    return any && world->commit(name);
}

bool TrackObjectTools::other_side(const std::span<const ObjectKey> keys) {
    return edit_attachments(
        keys, [](track::TrackAttachment& a) { a.side = a.side == track::TrackSide::right ? track::TrackSide::left : track::TrackSide::right; },
        tr("To the other side of the track"));
}

bool TrackObjectTools::turn_round(const std::span<const ObjectKey> keys) {
    return edit_attachments(
        keys,
        [](track::TrackAttachment& a) {
            // Where it stands kept: its side and its place ahead turn with it.
            a.reversed = !a.reversed;
            a.side = a.side == track::TrackSide::right ? track::TrackSide::left : track::TrackSide::right;
            a.ahead = -a.ahead;
        },
        tr("Turn round on the track"));
}

std::string TrackObjectTools::set_head_way(const ObjectKey& key, const std::uint32_t sub_object,
                                           const std::optional<std::pair<scene::ObjectId, std::uint32_t>>& way, const std::string& name) {
    auto* world = frame_.world;
    auto* object = world ? world->find(key) : nullptr;
    auto* signal = object ? object->get<track::TrackSignal>() : nullptr;
    if (!signal) return "not a signal on the track";
    if (const auto why = world->why_fixed(key); !why.empty()) return why;
    const auto head = std::find_if(signal->heads.begin(), signal->heads.end(), [&](const track::SignalHead& h) { return h.sub_object == sub_object; });
    if (head == signal->heads.end()) return "the signal has no head of that sub-object";
    if (way) {
        const auto* track = object->scene().find(way->first);
        if (!track || !track::is_track_object(*track)) return "no such track object";
        if (way->second >= track::track_path_count(*track, pieces())) return "the track object has no such path";
        if (auto why = why_not_a_way(way->first, way->second); !why.empty()) return why;
    }
    world->touch(key);
    head->route = way ? reflect::ObjectRef{way->first} : reflect::ObjectRef{};
    head->route_path = way ? way->second : 0;
    world->changed(key.scene);
    world->commit(name);
    return {};
}

std::string TrackObjectTools::why_not_a_way(const scene::ObjectId track, const std::uint32_t path) {
    const auto* built = track_.built().get(frame_);
    if (!built) return trf("The track not built: %s", track_.built().error().c_str());
    if (!built->switch_ways.contains({track, path})) return tr("Not a switch's track: choose a switch's branch");
    return {};
}

std::string TrackObjectTools::set_sub_object(const ObjectKey& key, const std::uint32_t sub_object, const bool shown, const std::string& name) {
    auto* world = frame_.world;
    auto* object = world ? world->find(key) : nullptr;
    auto* signal = object ? object->get<track::TrackSignal>() : nullptr;
    const auto* model = object ? object->get<scene::Model>() : nullptr;
    if (!signal || !model) return "not a signal on the track";
    if (const auto why = world->why_fixed(key); !why.empty()) return why;
    const auto config = signal_config();
    const auto* shape = config ? config->find_shape(file_name(model->file.path)) : nullptr;
    if (!shape) return "its shape is not in the route's sigcfg.dat";
    const auto sub = std::find_if(shape->sub_objects.begin(), shape->sub_objects.end(),
                                  [&](const formats::SignalSubObject& s) { return s.index == sub_object; });
    if (sub == shape->sub_objects.end() || sub_object >= 32) return "the shape has no such sub-object";
    world->touch(key);
    if (shown) signal->sub_objects |= 1u << sub_object;
    else signal->sub_objects &= ~(1u << sub_object);
    if (sub->kind == formats::SignalSubObjectKind::signal_head) {
        const auto has = std::any_of(signal->heads.begin(), signal->heads.end(), [&](const track::SignalHead& h) { return h.sub_object == sub_object; });
        if (shown && !has) {
            signal->heads.push_back(new_head(*sub, *object));
            std::sort(signal->heads.begin(), signal->heads.end(), [](const track::SignalHead& x, const track::SignalHead& y) { return x.sub_object < y.sub_object; });
        } else if (!shown) {
            std::erase_if(signal->heads, [&](const track::SignalHead& h) { return h.sub_object == sub_object; });
        }
    }
    world->changed(key.scene);
    world->commit(name);
    return {};
}

std::vector<ObjectKey> TrackObjectTools::chosen_on_track() const {
    std::vector<ObjectKey> out;
    if (!frame_.world) return out;
    for (const auto& key : frame_.world->choice()) {
        if (!key.scene.track) continue;
        const auto* object = frame_.world->find(key);
        if (object && object->get<track::TrackAttachment>()) out.push_back(key);
    }
    return out;
}

// The picture

std::optional<ImVec2> TrackObjectTools::on_screen(const glm::dvec3& route, const ImVec2 pos, const ImVec2 size) const {
    const auto& camera = frame_.frame->edit_camera;
    const auto origin = route_metres(camera.origin);
    const glm::vec3 p(route - origin);
    const glm::mat4 projection = glm::perspective(camera.fov, camera.aspect, 0.05f, 10000.0f);
    const glm::vec4 clip = projection * camera.view * glm::vec4(p, 1.0f);
    if (clip.w <= 0.05f) return std::nullopt;
    const float x = clip.x / clip.w, y = clip.y / clip.w;
    if (std::abs(x) > 4.0f || std::abs(y) > 4.0f) return std::nullopt;
    return ImVec2{pos.x + (x + 1.0f) * 0.5f * size.x, pos.y + (1.0f - y) * 0.5f * size.y};
}

void TrackObjectTools::drag_to(const glm::dvec3& point) {
    auto* world = frame_.world;
    auto* object = world && dragging_ ? world->find(*dragging_) : nullptr;
    auto* a = object ? object->get<track::TrackAttachment>() : nullptr;
    if (!a) return;
    const auto found = track_place(point, reach);
    if (!found) return;
    // The way it faces kept on a path that runs the other way.
    const auto before = track::attached_place(object->scene(), *a, pieces());
    double distance = found->distance;
    if (step > 0.0) {
        double length = distance;
        for (const auto& e : index().entries)
            if (e.track == found->track && e.path == found->path) length = e.line.length;
        distance = std::clamp(std::round(distance / step) * step, 0.0, length);
    }
    if (a->track.id == found->track && a->path == found->path && std::abs(a->distance - distance) < 1e-6) return;
    world->touch(*dragging_);
    a->track = reflect::ObjectRef{found->track};
    a->path = found->path;
    a->distance = distance;
    if (before) a->reversed = std::cos(before->track.heading - found->pose.heading) < 0.0;
    track::follow_track(*object, pieces());
    world->changed(dragging_->scene);
}

void TrackObjectTools::end_drag(const bool keep) {
    if (!dragging_) return;
    const auto key = *dragging_;
    dragging_.reset();
    if (!frame_.world) return;
    if (!keep) {
        frame_.world->cancel();
        return;
    }
    // A generator dragged: its posts made again where it is now, in the
    // move's step (not on the way).
    if (auto* object = frame_.world->find(key); object && object->get<track::TrackChainage>())
        if (const auto* a = object->get<track::TrackAttachment>(); a && (track::spot_of(*a) != drag_from_.first || a->reversed != drag_from_.second)) {
            track::ChainageMade made;
            const auto error = fill_chainage(*object, made);
            last_result_ = error.empty() ? trf("Made %zu kilometre posts and %zu pickets along %.0f m.", made.posts, made.pickets, made.covered) : error;
        }
    frame_.world->commit(tr("Move along the track"));
}

void TrackObjectTools::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered) {
    has_mouse_ = false;
    preview_line_.clear();
    cursor_.reset();
    const bool shown = frame_.world && frame_.world->active() && frame_.tab == Tab::edit && frame_.frame && frame_.frame->edit_camera.valid && size.x > 0.0f
                       && size.y > 0.0f;
    if (shown && (frame_.tool != Tool::track_objects || placing != TrackPlacing::catenary)) lines_.draw_chosen(pos, size);
    if (!shown || frame_.tool != Tool::track_objects) {
        if (dragging_) end_drag(true);
        return;
    }
    const auto& io = ImGui::GetIO();
    if (hovered && frame_.bridge && frame_.bridge->ground_under) {
        const float x = (io.MousePos.x - pos.x) / size.x, y = (io.MousePos.y - pos.y) / size.y;
        if (x >= 0.0f && y >= 0.0f && x <= 1.0f && y <= 1.0f)
            if (const auto hit = frame_.bridge->ground_under(x, y)) cursor_ = route_metres(hit->place);
    }
    if (placing == TrackPlacing::train_path) {
        paths_.draw_in_picture(pos, size, hovered, cursor_);
        has_mouse_ = paths_.has_mouse();
        return;
    }
    if (placing == TrackPlacing::catenary) {
        lines_.draw_in_picture(pos, size, hovered, cursor_);
        has_mouse_ = lines_.has_mouse();
        return;
    }
    auto* s = track_scene();
    if (!s) return;
    auto* list = ImGui::GetWindowDrawList();
    const auto& camera = frame_.frame->edit_camera;
    const auto eye = route_metres(camera.origin) + glm::dvec3(camera.eye);
    const auto pieces_now = pieces();
    // A letter being typed: given before what a click does here; the right
    // button (the camera flies by the keys) leaves its field.
    if (name_edit_ && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) take_name();
    if (hovered && io.WantTextInput && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) ImGui::SetWindowFocus(nullptr);
    // The objects on the track near the camera; the one under the mouse.
    std::optional<ObjectKey> under;
    float under_pixels = pick_pixels;
    std::vector<std::tuple<double, ImVec2, const track::TrackSignal*, bool>> signals; // on screen
    const auto chosen = chosen_on_track();
    for (const auto* object : s->ordered()) {
        const auto* a = object->get<track::TrackAttachment>();
        if (!a || object->parent()) continue;
        const auto& p = object->transform().position;
        if (glm::length(p - eye) > drawn_within) continue;
        const auto at = on_screen(p, pos, size);
        if (!at) continue;
        const ObjectKey key{SceneKey::track_scene(), object->id()};
        const bool is_chosen = std::find(chosen.begin(), chosen.end(), key) != chosen.end();
        if (is_chosen) {
            // Its place on the track and the way its trains run.
            if (const auto place = track::attached_place(*s, *a, pieces_now)) {
                const auto on_track = on_screen(place->track.position, pos, size);
                const auto ahead = on_screen(place->track.position + forward_of(place->track.heading) * 6.0, pos, size);
                if (on_track) list->AddLine(*at, *on_track, colour_chosen, 1.5f);
                if (on_track && ahead) {
                    list->AddLine(*on_track, *ahead, colour_chosen, 3.0f);
                    list->AddCircleFilled(*ahead, 4.0f, colour_chosen);
                }
            }
            list->AddCircleFilled(*at, 6.0f, colour_chosen);
        } else {
            list->AddCircle(*at, 4.0f, colour_marker, 0, 1.5f);
        }
        if (const auto* signal = object->get<track::TrackSignal>()) signals.emplace_back(glm::length(p - eye), *at, signal, is_chosen);
        const float dx = at->x - io.MousePos.x, dy = at->y - io.MousePos.y;
        const float d = std::sqrt(dx * dx + dy * dy);
        if (hovered && d < under_pixels) {
            under_pixels = d;
            under = key;
        }
    }
    draw_letters(list, signals);
    // Platforms' and sidings' spans along the track.
    draw_spans(list, pos, size, eye, chosen);
    // A drag under way: along the track under the cursor.
    if (dragging_) {
        has_mouse_ = true;
        if (cursor_) drag_to(*cursor_);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) end_drag(true);
        if (const auto* object = frame_.world->find(*dragging_))
            if (const auto* a = object->get<track::TrackAttachment>()) {
                preview_line_ = trf("%s: %s, %.1f m along it", World::label(*object).c_str(), World::track_label(s->find(a->track.id), a->path).c_str(),
                                    a->distance);
                label_at(list, io.MousePos, preview_line_);
            }
        return;
    }
    // A head's way: the track clicked.
    if (choosing_way_) {
        has_mouse_ = hovered;
        const auto found = cursor_ ? track_place(*cursor_, reach) : std::nullopt;
        std::string why_not;
        if (found)
            if (const auto* t = s->find(found->track)) {
                why_not = why_not_a_way(found->track, found->path);
                if (const auto line = track::track_path(*t, found->path, pieces_now)) {
                    const int steps = std::clamp(static_cast<int>(std::ceil(line->length / 1.0)), 2, 400);
                    std::optional<ImVec2> last;
                    for (int i = 0; i <= steps; ++i) {
                        const auto p = on_screen(line->pose(line->length * i / steps).position, pos, size);
                        if (p && last) list->AddLine(*last, *p, why_not.empty() ? colour_way : colour_not_way, 3.0f);
                        last = p;
                    }
                }
                preview_line_ = why_not.empty()
                                    ? trf("The head's way: %s, path %u (a click takes it; Esc: no change)", World::label(*t).c_str(), found->path)
                                    : trf("%s, path %u: %s", World::label(*t).c_str(), found->path, why_not.c_str());
            }
        if (preview_line_.empty()) preview_line_ = tr("Click the track of the switch the head is for (Esc: no change).");
        label_at(list, io.MousePos, preview_line_);
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt && found) {
            const auto [key, sub] = *choosing_way_;
            choosing_way_.reset();
            const auto error = set_head_way(key, sub, std::pair{found->track, found->path}, tr("Set a signal head's way"));
            last_result_ = error.empty() ? std::string(tr("The head's way set: the build works its link out.")) : error;
        }
        return;
    }
    // Under the mouse: an object on the track, taken and dragged.
    if (under) {
        has_mouse_ = true;
        if (const auto* object = frame_.world->find(*under)) preview_line_ = trf("%s: drag it along the track", World::label(*object).c_str());
        label_at(list, io.MousePos, preview_line_);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt) {
            frame_.world->choose(std::span(&*under, 1), io.KeyShift ? ChooseMode::add : ChooseMode::replace);
            if (frame_.world->why_fixed(*under).empty()) {
                dragging_ = under;
                if (const auto* object = frame_.world->find(*under))
                    if (const auto* a = object->get<track::TrackAttachment>()) drag_from_ = {track::spot_of(*a), a->reversed};
            }
        }
        return;
    }
    // A new object where it would go.
    if (!cursor_) return;
    const auto config = placing == TrackPlacing::signal ? signal_config() : nullptr;
    const auto* shape = config && !chosen_shape.empty() ? config->find_shape(chosen_shape) : nullptr;
    const bool spans = this->placing == TrackPlacing::platform || this->placing == TrackPlacing::siding;
    const bool ready = placing == TrackPlacing::signal           ? shape != nullptr
                       : spans                                   ? true
                       : placing == TrackPlacing::level_crossing ? !crossing_model.empty()
                                                                 : !post_model.empty();
    auto placing = placing_at(*cursor_, reach);
    // Platforms, sidings and crossings: on the track itself.
    if (placing && (spans || this->placing == TrackPlacing::level_crossing)) placing->sideways = 0.0;
    if (!placing) {
        preview_line_ = trf("No track within %.0f m.", reach);
        label_at(list, io.MousePos, preview_line_);
        return;
    }
    has_mouse_ = hovered;
    const double facing = placing->at.pose.heading + (placing->reversed ? pi : 0.0);
    const double aside = placing->side == track::TrackSide::right ? placing->sideways : -placing->sideways;
    const auto stands = placing->at.pose.position + right_of(facing) * aside;
    const auto on_track = on_screen(placing->at.pose.position, pos, size);
    const auto at = on_screen(stands, pos, size);
    const auto ahead = on_screen(placing->at.pose.position + forward_of(facing) * 6.0, pos, size);
    if (on_track && at) list->AddLine(*on_track, *at, colour_new, 1.5f);
    if (on_track && ahead) {
        list->AddLine(*on_track, *ahead, colour_new, 3.0f);
        list->AddCircleFilled(*ahead, 4.0f, colour_new);
    }
    if (at) list->AddCircleFilled(*at, 6.0f, ready ? colour_new : IM_COL32(200, 200, 200, 160));
    const auto* t = s->find(placing->at.track);
    const char* side = placing->side == track::TrackSide::right ? tr("on their right (Tab)") : tr("on their left (Tab)");
    std::string line;
    switch (this->placing) {
    case TrackPlacing::signal: line = shape ? shape->file : std::string(tr("Choose a signal in the Track objects window.")); break;
    case TrackPlacing::speed_post:
        line = post_model.empty() ? std::string(tr("Choose the speed post's model in the Track objects window.")) : file_name(post_model);
        break;
    case TrackPlacing::chainage:
        line = post_model.empty() ? std::string(tr("Choose the kilometre posts' model in the Track objects window."))
                                  : trf("Kilometre posts from %.3f km, growing the way these trains run", chainage_start);
        break;
    case TrackPlacing::platform: line = trf("A platform %.0f m long the way these trains run", platform_spec.length); break;
    case TrackPlacing::siding: line = trf("A siding %.0f m long the way these trains run", siding_spec.length); break;
    case TrackPlacing::level_crossing:
        line = crossing_model.empty() ? std::string(tr("Choose the level crossing's model in the Track objects window.")) : file_name(crossing_model);
        break;
    case TrackPlacing::train_path:
    case TrackPlacing::catenary: break; // their own parts (above)
    }
    line += "\n" + trf("%s, %.1f m along it", World::track_label(t, placing->at.path).c_str(), placing->at.distance) + "; "
            + (placing->reversed ? tr("for the trains running against the path") : tr("for the trains running along the path")) + ", " + side;
    preview_line_ = line;
    label_at(list, io.MousePos, line);
    if (ready && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt) {
        std::string error;
        switch (this->placing) {
        case TrackPlacing::signal:
            if (const auto key = place_signal(shape->file, *placing, {}, error)) {
                last_result_ = trf("Placed %s.", shape->file.c_str());
                focus_name_ = true; // its letter typed at once
            } else {
                last_result_ = error;
            }
            break;
        case TrackPlacing::speed_post:
            if (const auto key = place_speed_post(post_model, *placing, post, {}, error)) last_result_ = trf("Placed %s.", file_name(post_model).c_str());
            else last_result_ = error;
            break;
        case TrackPlacing::chainage:
            if (!place_chainage(*placing, {}, error) || !error.empty()) last_result_ = error;
            break;
        case TrackPlacing::platform:
        case TrackPlacing::siding:
            if (place_span(*placing, this->placing == TrackPlacing::siding ? siding_spec : platform_spec, {}, error))
                last_result_ = this->placing == TrackPlacing::siding ? tr("Placed a siding.") : tr("Placed a platform.");
            else last_result_ = error;
            break;
        case TrackPlacing::level_crossing:
            if (place_crossing(crossing_model, *placing, crossing_abreast, {}, error)) last_result_ = trf("Placed %s.", file_name(crossing_model).c_str());
            else last_result_ = error;
            break;
        case TrackPlacing::train_path:
        case TrackPlacing::catenary: break;
        }
    }
}

bool TrackObjectTools::shortcuts(const bool picture) {
    if (frame_.tool != Tool::track_objects || !picture || ImGui::GetIO().WantTextInput || dragging_) return false;
    if (placing == TrackPlacing::train_path) return ImGui::IsKeyPressed(ImGuiKey_F, false) && paths_.turn_key();
    if (placing == TrackPlacing::catenary) return false;
    const auto chosen = chosen_on_track();
    if (ImGui::IsKeyPressed(ImGuiKey_Tab, false)) {
        if (chosen.empty()) stand = stand == track::TrackSide::right ? track::TrackSide::left : track::TrackSide::right;
        else other_side(chosen);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F, false) && !chosen.empty()) {
        turn_round(chosen);
        return true;
    }
    return false;
}

bool TrackObjectTools::escape() {
    if (frame_.tool != Tool::track_objects) return false;
    if (placing == TrackPlacing::train_path) return paths_.escape();
    if (placing == TrackPlacing::catenary) return lines_.escape();
    if (dragging_) {
        end_drag(false);
        return true;
    }
    if (choosing_way_) {
        choosing_way_.reset();
        return true;
    }
    return false;
}

std::string TrackObjectTools::status() const {
    if (frame_.tool != Tool::track_objects) return {};
    auto line = placing == TrackPlacing::train_path ? paths_.status()
                : placing == TrackPlacing::catenary ? lines_.status()
                : preview_line_.empty()             ? last_result_
                                                    : preview_line_;
    // Its lines on one: a full stop between two.
    for (auto at = line.find('\n'); at != std::string::npos; at = line.find('\n', at))
        line.replace(at, 1, at == 0 || std::ispunct(static_cast<unsigned char>(line[at - 1])) ? " " : ". ");
    return line;
}

// "Check the signals"

void TrackObjectTools::start_check() {
    if (check_job_.valid()) return;
    check_ = {};
    const auto fail = [this](std::string error) {
        check_.done = true;
        check_.error = std::move(error);
    };
    auto* s = track_scene();
    if (!s) return fail("the live world is off: open the project whose built route the game shows");
    const auto* built = track_.built().get(frame_);
    if (!built) return fail(track_.built().error());
    auto network = track_.built().network(frame_);
    const auto vfs = frame_.bridge && frame_.bridge->vfs ? frame_.bridge->vfs() : nullptr;
    const auto content = frame_.frame ? frame_.frame->route_content : nullptr;
    if (!network || !vfs || !content) return fail("the game's files or the route are not there");
    // The track scene's signals as the build places them, their heads named
    // by the built numbers.
    struct Made {
        std::vector<formats::WorldObjectPlacement> placements;
        std::vector<SignalCheck::Problem> who; // by placement
        std::set<std::tuple<std::int32_t, std::int32_t, std::uint32_t>> stood_for;
        bool owned = false;
    };
    auto made = std::make_shared<Made>();
    for (const auto* object : s->ordered()) {
        if (const auto* owned = object->get<track::TrackItemsOwned>())
            made->owned = made->owned || std::find(owned->kinds.begin(), owned->kinds.end(), formats::to_string(formats::TrackItemKind::signal)) != owned->kinds.end();
        const auto* signal = object->get<track::TrackSignal>();
        if (!signal || object->parent() || !object->active_in_hierarchy()) continue;
        if (const auto* link = object->get<scene::MstsLink>()) made->stood_for.emplace(link->tile_x, link->tile_z, link->uid);
        formats::WorldObjectPlacement p;
        p.kind = formats::WorldObjectKind::signal;
        if (const auto* model = object->get<scene::Model>()) p.shape_file = core::utf8_path(model->file.path);
        const auto& t = object->transform();
        const auto tx = static_cast<std::int32_t>(std::floor((t.position.x + tile_size * 0.5) / tile_size));
        const auto tz = static_cast<std::int32_t>(std::floor((t.position.z + tile_size * 0.5) / tile_size));
        p.position = {tx, tz, t.position.x - tx * tile_size, t.position.y, t.position.z - tz * tile_size};
        p.signal_sub_objects = signal->sub_objects;
        for (const auto& head : signal->heads) {
            const auto it = built->item_numbers.find({object->id(), head.sub_object});
            p.signal_units.push_back({head.sub_object, it == built->item_numbers.end() ? 0xFFFFFFFFu : it->second});
        }
        SignalCheck::Problem who;
        who.object = object->id();
        who.tile_x = tx;
        who.tile_z = tz;
        who.name = World::label(*object);
        made->who.push_back(std::move(who));
        made->placements.push_back(std::move(p));
    }
    const auto route = content->route();
    check_job_ = std::async(std::launch::async, [made, network, vfs, content, route]() {
        const auto started = std::chrono::steady_clock::now();
        SignalCheck out;
        out.done = true;
        try {
            auto config = std::make_shared<formats::SignalConfig>(formats::load_signal_config(*vfs, route));
            if (!config->ok()) {
                out.error = "sigcfg.dat: " + config->error;
                return out;
            }
            auto scripts = std::make_shared<formats::SignalScriptFile>(formats::load_signal_scripts(*vfs, route, *config));
            auto placements = made->placements;
            auto who = made->who;
            out.from_scene = placements.size();
            // The tiles' own signals (a route whose signals the scene does
            // not hold), not the scene's copies.
            if (!made->owned)
                for (const auto& [tile, file] : content->world_tiles()) {
                    const auto read = content->read_world_tile(file);
                    for (const auto& object : read.objects) {
                        if (object.kind != formats::WorldObjectKind::signal || object.uid >= track::track_uid_base) continue;
                        if (made->stood_for.contains({read.tile_x, read.tile_z, object.uid})) continue;
                        placements.push_back(object);
                        SignalCheck::Problem w;
                        w.tile_x = read.tile_x;
                        w.tile_z = read.tile_z;
                        w.uid = object.uid;
                        w.name = core::path_text(object.shape_file.filename()) + " #" + std::to_string(object.uid);
                        who.push_back(std::move(w));
                        ++out.from_tiles;
                    }
                }
            const simulation::SignalSystem signals(*network, config, scripts, std::move(placements));
            out.objects = signals.objects().size();
            out.heads = signals.heads().size();
            for (const auto& head : signals.heads()) {
                const bool unplaced = !head.placed, unknown = !head.type, no_script = head.type && !head.script;
                out.placed += head.placed ? 1 : 0;
                out.unplaced += unplaced ? 1 : 0;
                out.unknown_types += unknown ? 1 : 0;
                out.without_script += no_script ? 1 : 0;
                if ((!unplaced && !unknown) || out.problems.size() >= 500 || head.object >= who.size()) continue;
                auto problem = who[head.object];
                problem.sub_object = head.sub_object;
                problem.item = head.track_item;
                problem.unplaced = unplaced;
                problem.unknown_type = unknown;
                problem.no_script = no_script;
                out.problems.push_back(std::move(problem));
            }
            for (const auto& m : signals.messages()) {
                if (out.messages.size() >= 50) break;
                out.messages.push_back(m);
            }
        } catch (const std::exception& e) {
            out.error = e.what();
        }
        out.took_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        return out;
    });
}

const SignalCheck& TrackObjectTools::finish_check() {
    if (check_job_.valid()) check_ = check_job_.get();
    return check_;
}

// The window

std::string TrackObjectTools::placed_text(const scene::Object& object) const {
    std::string out = trf("Chosen: %s", World::label(object).c_str());
    if (const auto* a = object.get<track::TrackAttachment>())
        out += "\n" + trf("%s, %.2f m along it", World::track_label(object.scene().find(a->track.id), a->path).c_str(), a->distance) + "; "
               + (a->reversed ? tr("for the trains running against the path") : tr("for the trains running along the path")) + ", "
               + (a->side == track::TrackSide::right ? tr("standing on their right") : tr("standing on their left")) + ", "
               + trf("%.2f m from the track's centre line", a->sideways);
    return out;
}

void TrackObjectTools::chosen_ui() {
    auto* world = frame_.world;
    const auto chosen = chosen_on_track();
    if (chosen.empty()) {
        ui::wrapped_hint(tr("Choose an object on the track (a click on its mark in the picture) to change it here."));
        return;
    }
    const auto key = chosen.back();
    auto* object = world->find(key);
    if (!object) return;
    ui::wrapped_text(placed_text(*object).c_str());
    if (ImGui::Button(tr("To the other side (Tab)"))) other_side(key);
    ui::same_line_for(tr("Turn round (F)"));
    if (ImGui::Button(tr("Turn round (F)"))) turn_round(key);
    if (const auto* by = object->get<track::TrackGenerated>()) {
        const auto* g = object->scene().find(by->by.id);
        ui::wrapped_hint(trf("Made by %s: its next making replaces it.", g ? World::label(*g).c_str() : tr("(its generator is gone)")).c_str());
    }
    if (object->get<track::TrackSpeedPost>()) return speed_post_chosen_ui(key, *object);
    if (object->get<track::TrackChainage>()) return chainage_chosen_ui(key, *object);
    if (track::is_track_span_object(*object)) return span_chosen_ui(key, *object);
    if (object->get<track::TrackLevelCrossing>()) return crossing_chosen_ui(key, *object);
}

void TrackObjectTools::sub_objects_ui(const ObjectKey& key, const formats::SignalShape& shape) {
    const auto* object = frame_.world->find(key);
    const auto* signal = object ? object->get<track::TrackSignal>() : nullptr;
    if (!signal || !ImGui::CollapsingHeader(tr("Sub-objects shown"))) return;
    for (const auto& sub : shape.sub_objects) {
        if (sub.index >= 32) continue;
        bool shown = (signal->sub_objects >> sub.index) & 1u;
        const std::string label = trf("%u %s (%s%s)", sub.index, sub.name.c_str(), tr(kind_name(sub.kind)),
                                      sub.optional ? (sub.default_on ? tr(", optional, on by default") : tr(", optional")) : tr(", always"))
                                  + "##sub" + std::to_string(sub.index);
        ImGui::BeginDisabled(!sub.optional && shown);
        if (ui::wrapped_checkbox(label.c_str(), &shown)) {
            const auto error = set_sub_object(key, sub.index, shown, shown ? tr("Show a signal's sub-object") : tr("Hide a signal's sub-object"));
            if (!error.empty()) last_result_ = error;
        }
        ImGui::EndDisabled();
    }
}

void TrackObjectTools::draw_window() {
    name_drawn_ = false;
    window();
    focus_name_ = false;
    // Its field gone (another signal chosen, the window closed): given.
    if (name_edit_ && !name_drawn_) take_name();
}

void TrackObjectTools::window() {
    const bool tool_on = frame_.tool == Tool::track_objects;
    const bool chosen = tool_on && last_tool_ != Tool::track_objects;
    if (!tool_on && last_tool_ == Tool::track_objects) window_open_ = false; // its tab goes with the tool
    last_tool_ = frame_.tool;
    if (chosen) window_open_ = true;
    if (!window_open_) return;
    ui::dockable_next_window();
    ImGui::SetNextWindowSize({380.0f, 620.0f}, ImGuiCond_FirstUseEver);
    if (chosen) ImGui::SetNextWindowFocus();
    const std::string title = std::string(tr("Track objects")) + "###editor_track_objects";
    if (!ImGui::Begin(title.c_str(), &window_open_)) {
        ImGui::End();
        return;
    }
    if (!frame_.world || !frame_.world->active()) {
        ui::wrapped_hint(tr("Objects on the track are placed on the open project's built route (the Edit tab)."));
        ImGui::End();
        return;
    }
    if (!tool_on) ui::wrapped_hint(tr("Choose the Track objects tool (U) to place and move them in the picture."));
    ui::wrapped_text(tr("A click on the track places:"));
    {
        // In a row while they fit the window (a radio: its circle and text).
        const std::pair<const char*, TrackPlacing> choices[] = {
            {tr("a signal"), TrackPlacing::signal},     {tr("a speed post"), TrackPlacing::speed_post}, {tr("kilometre posts"), TrackPlacing::chainage},
            {tr("a platform"), TrackPlacing::platform}, {tr("a siding"), TrackPlacing::siding},         {tr("a level crossing"), TrackPlacing::level_crossing},
            {tr("a train path"), TrackPlacing::train_path},
            {tr("a contact line"), TrackPlacing::catenary},
        };
        bool first = true;
        for (const auto& [label, value] : choices) {
            if (!first) ui::same_line_if_fits(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label, nullptr, true).x);
            first = false;
            if (ImGui::RadioButton(label, placing == value)) placing = value;
        }
    }
    if (placing == TrackPlacing::train_path || placing == TrackPlacing::catenary) {
        if (placing == TrackPlacing::train_path) paths_.draw_ui();
        else lines_.draw_ui();
        ImGui::End();
        return;
    }
    // What is chosen first, then what a click places.
    const auto config = signal_config();
    const auto signals = chosen_signals();
    const bool any_chosen = !signals.empty() || !chosen_on_track().empty();
    if (!signals.empty()) {
        signals_ui(signals);
    } else if (any_chosen) {
        ImGui::SeparatorText(tr("The chosen object"));
        chosen_ui();
    }
    if (any_chosen) ImGui::SeparatorText(tr("New objects"));
    if (!config_error_.empty() && placing == TrackPlacing::signal) ui::wrapped_text(trf("sigcfg.dat: %s", config_error_.c_str()).c_str());
    ui::wrapped_text(tr("New objects stand (Tab changes it):"));
    if (ImGui::RadioButton(tr("on their trains' right"), stand == track::TrackSide::right)) stand = track::TrackSide::right;
    ui::same_line_for(tr("on their trains' left"));
    if (ImGui::RadioButton(tr("on their trains' left"), stand == track::TrackSide::left)) stand = track::TrackSide::left;
    double_row(tr("From the track's centre line, m"), "##objects_sideways", sideways, 0.1, 0.5, "%.2f");
    double_row(tr("The track found within, m"), "##objects_reach", reach, 1.0, 5.0, "%.0f");
    double_row(tr("Dragged along in steps of, m (0: freely)"), "##objects_step", step, 0.5, 1.0, "%.2f");
    sideways = std::clamp(sideways, 0.0, 50.0);
    reach = std::clamp(reach, 1.0, 200.0);
    step = std::clamp(step, 0.0, 100.0);
    ui::wrapped_hint(tr("A click on the track places it, a click on a mark chooses, a drag moves."));
    if (placing == TrackPlacing::speed_post || placing == TrackPlacing::chainage) speed_post_window();
    else if (placing == TrackPlacing::platform || placing == TrackPlacing::siding) span_window();
    else if (placing == TrackPlacing::level_crossing) crossing_window();
    else ImGui::SeparatorText(tr("The route's signals (sigcfg.dat)"));
    if (placing == TrackPlacing::signal && config && config->ok()) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        char buffer[128];
        std::snprintf(buffer, sizeof buffer, "%s", filter_.c_str());
        if (ImGui::InputTextWithHint("##objects_filter", tr("Filter by name"), buffer, sizeof buffer)) filter_ = buffer;
        const auto wanted = lower(filter_);
        if (ImGui::BeginChild("##objects_shapes", {0.0f, 180.0f}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
            for (const auto& shape : config->shapes) {
                const std::string name = shape.file + (shape.description.empty() ? "" : " - " + shape.description);
                if (!wanted.empty() && lower(name).find(wanted) == std::string::npos) continue;
                if (ImGui::Selectable(name.c_str(), lower(shape.file) == lower(chosen_shape))) chosen_shape = shape.file;
            }
        }
        ImGui::EndChild();
        ui::wrapped_text(chosen_shape.empty() ? tr("No signal chosen.") : trf("Chosen: %s", chosen_shape.c_str()).c_str());
    }
    if (!any_chosen) {
        ImGui::SeparatorText(tr("The chosen object"));
        chosen_ui();
    }
    if (!preview_line_.empty()) {
        ImGui::Separator();
        ui::wrapped_text(preview_line_.c_str());
    }
    if (!last_result_.empty()) ui::wrapped_hint(last_result_.c_str());
    ImGui::SeparatorText(tr("Check the signals"));
    ImGui::BeginDisabled(checking());
    if (ImGui::Button(checking() ? tr("Checking the signals...") : tr("Check the signals"))) start_check();
    ImGui::EndDisabled();
    ui::wrapped_hint(tr("Lists the heads not on the track and the types sigcfg.dat does not know."));
    if (check_.done) {
        if (!check_.error.empty()) {
            ui::wrapped_text(trf("The check failed: %s", check_.error.c_str()).c_str());
        } else {
            ui::wrapped_text(trf("Signals %zu (the track scene's %zu, the tiles' %zu), heads %zu: on the track %zu, not on it %zu, types not "
                                 "known %zu, without a script %zu (%.0f ms).",
                                 check_.objects, check_.from_scene, check_.from_tiles, check_.heads, check_.placed, check_.unplaced,
                                 check_.unknown_types, check_.without_script, check_.took_ms)
                                 .c_str());
            if (!check_.problems.empty() && ImGui::BeginChild("##objects_problems", {0.0f, 160.0f}, ImGuiChildFlags_Borders,
                                                              ImGuiWindowFlags_HorizontalScrollbar)) {
                for (std::size_t i = 0; i < check_.problems.size(); ++i) {
                    const auto& p = check_.problems[i];
                    std::string what;
                    if (p.unplaced) what += tr("not on the track");
                    if (p.unknown_type) what += std::string(what.empty() ? "" : ", ") + tr("type not known");
                    const std::string line = trf("%s, head %u (item %u): %s", p.name.c_str(), p.sub_object, p.item, what.c_str()) + "##problem"
                                             + std::to_string(i);
                    if (ImGui::Selectable(line.c_str()) && p.object) {
                        const ObjectKey key{SceneKey::track_scene(), *p.object};
                        frame_.world->choose(std::span(&key, 1));
                    }
                }
            }
            if (!check_.problems.empty()) ImGui::EndChild();
        }
    }
    ImGui::End();
}

// Settings

json5::Value TrackObjectTools::settings_json() const {
    const char* places = placing == TrackPlacing::speed_post       ? "speed_post"
                         : placing == TrackPlacing::chainage       ? "chainage"
                         : placing == TrackPlacing::platform       ? "platform"
                         : placing == TrackPlacing::siding         ? "siding"
                         : placing == TrackPlacing::level_crossing ? "level_crossing"
                         : placing == TrackPlacing::train_path     ? "train_path"
                         : placing == TrackPlacing::catenary       ? "catenary"
                                                                   : "signal";
    return mcp::object_value({{"shape", mcp::string_value(chosen_shape)},
                              {"stand", mcp::string_value(stand == track::TrackSide::right ? "right" : "left")},
                              {"sideways", mcp::number_value(sideways)},
                              {"reach", mcp::number_value(reach)},
                              {"step", mcp::number_value(step)},
                              {"places", mcp::string_value(places)},
                              {"post_model", mcp::string_value(post_model)},
                              {"post_kind", mcp::number_value(static_cast<double>(post.kind))},
                              {"post_speed", mcp::number_value(post.speed)},
                              {"post_number", mcp::number_value(post.number)},
                              {"post_mph", mcp::boolean_value(post.mph)},
                              {"post_trains", mcp::number_value(post.trains)},
                              {"post_abreast", mcp::number_value(post.abreast)},
                              {"picket_model", mcp::string_value(picket_model)},
                              {"chainage_start", mcp::number_value(chainage_start)},
                              {"chainage_length", mcp::number_value(chainage_length)},
                              {"chainage_posts", mcp::number_value(chainage_posts)},
                              {"chainage_pickets", mcp::number_value(chainage_pickets)},
                              {"chainage_abreast", mcp::number_value(chainage_abreast)},
                              {"chainage_next_km", mcp::boolean_value(chainage_next_km)},
                              {"post_two_sided", mcp::boolean_value(post.two_sided)},
                              {"platform_name", mcp::string_value(platform_spec.name)},
                              {"platform_station", mcp::string_value(platform_spec.station)},
                              {"platform_length", mcp::number_value(platform_spec.length)},
                              {"platform_wait", mcp::number_value(platform_spec.min_wait)},
                              {"platform_passengers", mcp::number_value(platform_spec.passengers)},
                              {"siding_name", mcp::string_value(siding_spec.name)},
                              {"siding_length", mcp::number_value(siding_spec.length)},
                              {"crossing_model", mcp::string_value(crossing_model)},
                              {"crossing_abreast", mcp::number_value(crossing_abreast)},
                              {"contact_line", lines_.settings_json()}});
}

void TrackObjectTools::load_settings(const json5::Value& value) {
    if (!value.is_object()) return;
    chosen_shape = string_of(value.find("shape"), chosen_shape);
    stand = string_of(value.find("stand"), "right") == "left" ? track::TrackSide::left : track::TrackSide::right;
    sideways = std::clamp(number_of(value.find("sideways"), sideways), 0.0, 50.0);
    reach = std::clamp(number_of(value.find("reach"), reach), 1.0, 200.0);
    step = std::clamp(number_of(value.find("step"), step), 0.0, 100.0);
    const auto places = string_of(value.find("places"), "signal");
    placing = places == "speed_post"       ? TrackPlacing::speed_post
              : places == "chainage"       ? TrackPlacing::chainage
              : places == "platform"       ? TrackPlacing::platform
              : places == "siding"         ? TrackPlacing::siding
              : places == "level_crossing" ? TrackPlacing::level_crossing
              : places == "train_path"     ? TrackPlacing::train_path
              : places == "catenary"       ? TrackPlacing::catenary
                                           : TrackPlacing::signal;
    post.two_sided = bool_of(value.find("post_two_sided"), post.two_sided);
    platform_spec.name = string_of(value.find("platform_name"), platform_spec.name);
    platform_spec.station = string_of(value.find("platform_station"), platform_spec.station);
    platform_spec.length = std::clamp(number_of(value.find("platform_length"), platform_spec.length), 1.0, 10000.0);
    platform_spec.min_wait = static_cast<std::uint32_t>(std::clamp(number_of(value.find("platform_wait"), platform_spec.min_wait), 0.0, 36000.0));
    platform_spec.passengers = static_cast<std::uint32_t>(std::clamp(number_of(value.find("platform_passengers"), platform_spec.passengers), 0.0, 10000.0));
    siding_spec.name = string_of(value.find("siding_name"), siding_spec.name);
    siding_spec.length = std::clamp(number_of(value.find("siding_length"), siding_spec.length), 1.0, 10000.0);
    crossing_model = string_of(value.find("crossing_model"), crossing_model);
    crossing_abreast = std::clamp(number_of(value.find("crossing_abreast"), crossing_abreast), 0.0, 50.0);
    if (const auto* line = value.find("contact_line")) lines_.load_settings(*line);
    post_model = string_of(value.find("post_model"), post_model);
    post.kind = static_cast<track::SpeedPostKind>(std::clamp(static_cast<int>(number_of(value.find("post_kind"), 0.0)), 0, 3));
    post.speed = static_cast<float>(std::clamp(number_of(value.find("post_speed"), post.speed), 0.0, 400.0));
    post.number = static_cast<float>(number_of(value.find("post_number"), post.number));
    post.mph = bool_of(value.find("post_mph"), post.mph);
    const auto trains = static_cast<std::uint32_t>(number_of(value.find("post_trains"), post.trains));
    post.trains = trains == 0x20u || trains == 0x40u ? trains : 0x80u;
    post.abreast = std::clamp(number_of(value.find("post_abreast"), post.abreast), 0.0, 50.0);
    picket_model = string_of(value.find("picket_model"), picket_model);
    chainage_start = number_of(value.find("chainage_start"), chainage_start);
    chainage_length = std::clamp(number_of(value.find("chainage_length"), chainage_length), 0.0, 2000000.0);
    chainage_posts = std::clamp(number_of(value.find("chainage_posts"), chainage_posts), 10.0, 100000.0);
    chainage_pickets = std::clamp(number_of(value.find("chainage_pickets"), chainage_pickets), 0.0, 100000.0);
    chainage_abreast = std::clamp(number_of(value.find("chainage_abreast"), chainage_abreast), 0.0, 50.0);
    chainage_next_km = bool_of(value.find("chainage_next_km"), chainage_next_km);
}

// MCP

void TrackObjectTools::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto off = [this]() -> std::optional<mcp::ToolResult> {
        if (!frame_.world || !frame_.world->active()) return mcp::text_result("the live world is off: open the project whose built route the game shows", true);
        if (frame_.world->stepping()) return mcp::text_result("a gesture is under way in the editor: try again", true);
        return std::nullopt;
    };
    const auto place_from = [this](const json5::Value* value) -> std::optional<glm::dvec3> {
        if (!value || !value->is_object()) return std::nullopt;
        for (const char* needed : {"tile_x", "tile_z", "x", "z"})
            if (const auto* v = value->find(needed); !v || !v->is_number()) return std::nullopt;
        formats::RoutePosition place{static_cast<std::int32_t>(number_of(value->find("tile_x"), 0)),
                                     static_cast<std::int32_t>(number_of(value->find("tile_z"), 0)), number_of(value->find("x"), 0), 0.0,
                                     number_of(value->find("z"), 0)};
        if (const auto* y = value->find("y"); y && y->is_number()) place.y = y->number;
        return route_metres(place);
    };
    const auto object_key = [this](const json5::Value& args) -> std::optional<ObjectKey> {
        const auto* id = args.find("id");
        if (!id || !id->is_number()) return std::nullopt;
        const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(id->number)};
        return frame_.world && frame_.world->find(key) ? std::optional{key} : std::nullopt;
    };
    const auto describe = [this](const ObjectKey& key) {
        const auto* object = frame_.world->find(key);
        if (!object) return mcp::null_value();
        std::vector<std::pair<std::string, json5::Value>> members{{"id", mcp::number_value(static_cast<double>(key.id))},
                                                                  {"name", mcp::string_value(object->name)},
                                                                  {"place", place_value(object->transform().position)}};
        if (const auto* a = object->get<track::TrackAttachment>()) members.emplace_back("attachment", reflect::to_json5(*a));
        if (const auto* signal = object->get<track::TrackSignal>()) members.emplace_back("signal", reflect::to_json5(*signal));
        if (const auto* post = object->get<track::TrackSpeedPost>()) members.emplace_back("speed_post", reflect::to_json5(*post));
        if (const auto* chainage = object->get<track::TrackChainage>()) members.emplace_back("chainage", reflect::to_json5(*chainage));
        if (const auto* platform = object->get<track::TrackPlatform>()) members.emplace_back("platform", reflect::to_json5(*platform));
        if (const auto* siding = object->get<track::TrackSiding>()) members.emplace_back("siding", reflect::to_json5(*siding));
        if (const auto* crossing = object->get<track::TrackLevelCrossing>()) members.emplace_back("level_crossing", reflect::to_json5(*crossing));
        if (const auto* model = object->get<scene::Model>()) members.emplace_back("model", mcp::string_value(model->file.path));
        return mcp::object_value(std::move(members));
    };
    const auto result = [](json5::Value value) { return mcp::text_result(json5::write(value, {.strict = true})); };
    const auto place_schema = typed_schema("object", "A route place {tile_x, tile_z, x, z}: x metres east and z north of the tile's centre.");
    const auto id_schema = typed_schema("integer", "The object's id in the track scene.");

    endpoint.add_tool({
        .name = "track_signal_shapes",
        .title = "The route's signals",
        .description = "The route's sigcfg.dat signal shapes track_place_signal places (docs/editor.md stage 5): each shape's file, "
                       "description and sub-objects (index, name, kind, sigcfg type, optional, on by default). filter: part of the "
                       "file or description; offset, limit (up to 200).",
        .input_schema = object_schema({{"filter", typed_schema("string", "Part of the file or description.")},
                                       {"offset", typed_schema("integer", "The first (0 default).")},
                                       {"limit", typed_schema("integer", "How many (1..200, default 50).")}}),
        .call =
            [this, result](const json5::Value& args, const mcp::Reply& reply) {
                const auto config = signal_config();
                if (!config || !config->ok())
                    return reply(mcp::text_result("no sigcfg.dat: " + (config ? config->error : std::string("no route")), true));
                const auto wanted = lower(string_of(args.find("filter")));
                const auto offset = static_cast<std::size_t>(std::clamp(number_of(args.find("offset"), 0.0), 0.0, 1e9));
                const auto limit = static_cast<std::size_t>(std::clamp(number_of(args.find("limit"), 50.0), 1.0, 200.0));
                std::vector<json5::Value> list;
                std::size_t matched = 0;
                for (const auto& shape : config->shapes) {
                    if (!wanted.empty() && lower(shape.file + " " + shape.description).find(wanted) == std::string::npos) continue;
                    if (matched++ < offset || list.size() >= limit) continue;
                    std::vector<json5::Value> subs;
                    for (const auto& sub : shape.sub_objects)
                        subs.push_back(mcp::object_value({{"index", mcp::number_value(sub.index)},
                                                          {"name", mcp::string_value(sub.name)},
                                                          {"kind", mcp::string_value(kind_key(sub.kind))},
                                                          {"type", mcp::string_value(sub.signal_type)},
                                                          {"optional", mcp::boolean_value(sub.optional)},
                                                          {"default_on", mcp::boolean_value(sub.default_on)}}));
                    list.push_back(mcp::object_value({{"file", mcp::string_value(shape.file)},
                                                      {"description", mcp::string_value(shape.description)},
                                                      {"sub_objects", mcp::array_value(std::move(subs))}}));
                }
                reply(result(mcp::object_value({{"matched", mcp::number_value(static_cast<double>(matched))}, {"shapes", mcp::array_value(std::move(list))}})));
            },
    });

    endpoint.add_tool({
        .name = "track_place_signal",
        .title = "Place a signal on the track",
        .description = "A signal of the route's sigcfg.dat placed on the track nearest a place (one step of the undo; docs/editor.md stage "
                       "5): on that place's side of the track, for the trains that see it on their `stand` side (right default), "
                       "`sideways` metres from the track's centre line (2.5 default); its sub-objects those not optional and the "
                       "optional ones on by default, a head each SIGNAL_HEAD (items given by the build). `reversed` sets the way its "
                       "trains run (against the path) instead. Answers the object (id, attachment, signal).",
        .input_schema = object_schema({{"shape", typed_schema("string", "The sigcfg shape's file (track_signal_shapes).")},
                                       {"place", place_schema},
                                       {"stand", mcp::enum_schema({"right", "left"}, "The side of its trains it stands on.")},
                                       {"sideways", typed_schema("number", "Metres from the track's centre line.")},
                                       {"reversed", typed_schema("boolean", "For the trains running against the path (instead of by the side).")},
                                       {"reach", typed_schema("number", "The track found within these metres (25 default).")},
                                       {"track", typed_schema("integer", "A track object's id: put on that one alone (between tracks side by side).")},
                                       {"letter", typed_schema("string", "Its letter, the name RTS shows (track_signal_values changes it).")},
                                       {"name", typed_schema("string", "The object's name in the scene (default: the shape's).")}},
                                      {"shape", "place"}),
        .changes = true,
        .call =
            [this, off, place_from, describe, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                const auto at = place_from(args.find("place"));
                if (!at) return reply(mcp::text_result("place: {tile_x, tile_z, x, z} needed", true));
                const auto saved_stand = stand;
                const auto saved_sideways = sideways;
                if (const auto* v = args.find("stand"); v && v->is_string()) stand = v->string == "left" ? track::TrackSide::left : track::TrackSide::right;
                sideways = std::clamp(number_of(args.find("sideways"), sideways), 0.0, 50.0);
                auto placing = placing_at(*at, std::clamp(number_of(args.find("reach"), 25.0), 0.1, 500.0), only_track(args));
                stand = saved_stand;
                sideways = saved_sideways;
                if (!placing) return reply(mcp::text_result("no track there", true));
                if (const auto* v = args.find("reversed"); v && v->is_boolean()) placing->reversed = v->boolean;
                frame_.world->set_step_prefix("MCP: ");
                std::string error;
                const auto key = place_signal(string_of(args.find("shape")), *placing, string_of(args.find("name")), error, string_of(args.find("letter")));
                frame_.world->set_step_prefix({});
                if (!key) return reply(mcp::text_result(error, true));
                reply(result(describe(*key)));
            },
    });

    endpoint.add_tool({
        .name = "track_object_attach",
        .title = "Move an object on the track",
        .description = "An object on the track (TrackAttachment; docs/editor.md stage 5) changed, one step of the undo: `place` puts it "
                       "on the track nearest that route place (its way kept), `along` moves it that many metres along its path, "
                       "`distance` sets it; `other_side`: to the other side; `turn_round`: for the trains the other way, where it "
                       "stands; `side`, `sideways`, `height`, `ahead`, `turn` set its offsets. Its place follows. Answers the object.",
        .input_schema = object_schema({{"id", id_schema},
                                       {"place", place_schema},
                                       {"along", typed_schema("number", "Metres along its path (+ the way it runs).")},
                                       {"distance", typed_schema("number", "Metres from its path's start.")},
                                       {"other_side", typed_schema("boolean", "To the other side of the track.")},
                                       {"turn_round", typed_schema("boolean", "Turned round where it stands.")},
                                       {"side", mcp::enum_schema({"right", "left"}, "Its side of its facing.")},
                                       {"sideways", typed_schema("number", "Metres from the track's centre line.")},
                                       {"height", typed_schema("number", "Metres above the track.")},
                                       {"ahead", typed_schema("number", "Metres ahead of its place on the track.")},
                                       {"turn", typed_schema("number", "Degrees turned from the facing (right +).")}},
                                      {"id"}),
        .changes = true,
        .call =
            [this, off, place_from, object_key, describe, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                const auto key = object_key(args);
                auto* object = key ? frame_.world->find(*key) : nullptr;
                if (!object || !object->get<track::TrackAttachment>()) return reply(mcp::text_result("no object on the track of that id", true));
                std::optional<track::TrackPlaceFound> found;
                std::optional<double> facing;
                if (const auto at = place_from(args.find("place"))) {
                    found = track_place(*at, reach);
                    if (!found) return reply(mcp::text_result("no track near that place", true));
                    if (const auto place = track::attached_place(object->scene(), *object->get<track::TrackAttachment>(), pieces()))
                        facing = place->track.heading;
                }
                frame_.world->set_step_prefix("MCP: ");
                const bool changed = edit_attachment(
                    *key,
                    [&](track::TrackAttachment& a) {
                        if (found) {
                            a.track = reflect::ObjectRef{found->track};
                            a.path = found->path;
                            a.distance = found->distance;
                            if (facing) a.reversed = std::cos(*facing - found->pose.heading) < 0.0;
                        }
                        if (const auto* v = args.find("distance"); v && v->is_number()) a.distance = (std::max)(0.0, v->number);
                        if (const auto* v = args.find("along"); v && v->is_number()) a.distance = (std::max)(0.0, a.distance + v->number);
                        if (const auto* v = args.find("side"); v && v->is_string()) a.side = v->string == "left" ? track::TrackSide::left : track::TrackSide::right;
                        if (bool_of(args.find("other_side"), false)) a.side = a.side == track::TrackSide::right ? track::TrackSide::left : track::TrackSide::right;
                        if (bool_of(args.find("turn_round"), false)) {
                            a.reversed = !a.reversed;
                            a.side = a.side == track::TrackSide::right ? track::TrackSide::left : track::TrackSide::right;
                            a.ahead = -a.ahead;
                        }
                        a.sideways = number_of(args.find("sideways"), a.sideways);
                        a.height = number_of(args.find("height"), a.height);
                        a.ahead = number_of(args.find("ahead"), a.ahead);
                        a.turn = number_of(args.find("turn"), a.turn);
                    },
                    tr("Move an object on the track"));
                frame_.world->set_step_prefix({});
                auto value = describe(*key);
                mcp::set_member(value, "changed", mcp::boolean_value(changed));
                reply(result(std::move(value)));
            },
    });

    endpoint.add_tool({
        .name = "track_signal_head",
        .title = "A signal's head and sub-objects",
        .description = "A signal on the track (docs/editor.md stage 5), one step of the undo each: `way` {track, path} sets the head "
                       "(`sub_object`)'s way, the switch's track it is for (the build works its TrSignalDirs link out from it where "
                       "the head is new or moved), null clears it; `shown` shows or hides the sub-object (a head comes or goes with "
                       "it); `type` another sigcfg type for the head. Answers the object.",
        .input_schema = object_schema({{"id", id_schema},
                                       {"sub_object", typed_schema("integer", "The shape's sub-object (the head's).")},
                                       {"way", typed_schema("object", "{track: the track object's id, path} or null (no way).")},
                                       {"shown", typed_schema("boolean", "The sub-object shown or not.")},
                                       {"type", typed_schema("string", "The head's sigcfg type.")}},
                                      {"id", "sub_object"}),
        .changes = true,
        .call =
            [this, off, object_key, describe, result](const json5::Value& args, const mcp::Reply& reply) {
                if (auto o = off()) return reply(*o);
                const auto key = object_key(args);
                if (!key) return reply(mcp::text_result("no such object in the track scene", true));
                const auto sub = static_cast<std::uint32_t>(number_of(args.find("sub_object"), 0));
                frame_.world->set_step_prefix("MCP: ");
                std::string error;
                if (const auto* shown = args.find("shown"); shown && shown->is_boolean())
                    error = set_sub_object(*key, sub, shown->boolean, shown->boolean ? tr("Show a signal's sub-object") : tr("Hide a signal's sub-object"));
                if (const auto* type = args.find("type"); error.empty() && type && type->is_string())
                    error = set_head_type(std::span(&*key, 1), sub, type->string, tr("Change a signal head's type"));
                if (const auto* way = args.find("way"); error.empty() && way) {
                    std::optional<std::pair<scene::ObjectId, std::uint32_t>> to;
                    if (way->is_object())
                        to = std::pair{static_cast<scene::ObjectId>(number_of(way->find("track"), 0)), static_cast<std::uint32_t>(number_of(way->find("path"), 0))};
                    error = set_head_way(*key, sub, to, to ? tr("Set a signal head's way") : tr("Clear a signal head's way"));
                }
                frame_.world->set_step_prefix({});
                if (!error.empty()) return reply(mcp::text_result(error, true));
                reply(result(describe(*key)));
            },
    });

    endpoint.add_tool({
        .name = "track_check_signals",
        .title = "Check the signals",
        .description = "\"Check the signals\" (docs/editor.md stage 5): the game's signals built over the track as the build would "
                       "build it (the track scene's signals; a route whose scene holds no signals, the tiles' too); counts of the "
                       "signals, heads, those on the track, not on it, of types sigcfg.dat does not know and without a script; the "
                       "problem heads (up to 500) and the signals' messages. Waits for it.",
        .input_schema = object_schema({}),
        .call =
            [this, result](const json5::Value&, const mcp::Reply& reply) {
                start_check();
                const auto& c = finish_check();
                if (!c.error.empty()) return reply(mcp::text_result(c.error, true));
                std::vector<json5::Value> problems, messages;
                for (const auto& p : c.problems)
                    problems.push_back(mcp::object_value({{"object", p.object ? mcp::number_value(static_cast<double>(*p.object)) : mcp::null_value()},
                                                          {"name", mcp::string_value(p.name)},
                                                          {"tile_x", mcp::number_value(p.tile_x)},
                                                          {"tile_z", mcp::number_value(p.tile_z)},
                                                          {"uid", mcp::number_value(p.uid)},
                                                          {"sub_object", mcp::number_value(p.sub_object)},
                                                          {"item", mcp::number_value(p.item)},
                                                          {"unplaced", mcp::boolean_value(p.unplaced)},
                                                          {"unknown_type", mcp::boolean_value(p.unknown_type)}}));
                for (const auto& m : c.messages) messages.push_back(mcp::string_value(m));
                reply(result(mcp::object_value({{"signals", mcp::number_value(static_cast<double>(c.objects))},
                                                {"from_scene", mcp::number_value(static_cast<double>(c.from_scene))},
                                                {"from_tiles", mcp::number_value(static_cast<double>(c.from_tiles))},
                                                {"heads", mcp::number_value(static_cast<double>(c.heads))},
                                                {"placed", mcp::number_value(static_cast<double>(c.placed))},
                                                {"unplaced", mcp::number_value(static_cast<double>(c.unplaced))},
                                                {"unknown_types", mcp::number_value(static_cast<double>(c.unknown_types))},
                                                {"without_script", mcp::number_value(static_cast<double>(c.without_script))},
                                                {"took_ms", mcp::number_value(c.took_ms)},
                                                {"problems", mcp::array_value(std::move(problems))},
                                                {"messages", mcp::array_value(std::move(messages))}})));
            },
    });
    add_signal_tools(endpoint);
    add_speed_post_tools(endpoint);
    add_span_tools(endpoint);
    paths_.add_tools(endpoint);
    lines_.add_tools(endpoint);
}

} // namespace openrts::editor
