// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "objects.hpp"

#include "track_move.hpp"
#include "track_object_common.hpp"

#include "field_ui.hpp"
#include "picture_aside.hpp"

#include <openrts/assets/model_import.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/block.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/track/catenary.hpp>
#include <openrts/track/fence.hpp>
#include <openrts/track/platform_body.hpp>
#include <openrts/track/road.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>
#include <ImGuizmo.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <utility>

namespace openrts::editor {

using ui::tr;
using ui::trf;
namespace json5 = core::json5;
namespace look = ui::look;

namespace {

constexpr double tile_size = formats::route_tile_size;

formats::RoutePosition route_of(const RoutePose& pose) {
    return {pose.tile_x, pose.tile_z, pose.position.x, pose.position.y, pose.position.z};
}

// A route place with its tile the one it is in.
RoutePose normalised(RoutePose pose) {
    const auto off = [](const double metres) { return static_cast<std::int32_t>(std::floor((metres + tile_size * 0.5) / tile_size)); };
    const auto dx = off(pose.position.x), dz = off(pose.position.z);
    pose.tile_x += dx;
    pose.tile_z += dz;
    pose.position.x -= dx * tile_size;
    pose.position.z -= dz * tile_size;
    return pose;
}

} // namespace

// The component types' names as the Inspector shows them.
std::string component_title(const std::string_view name) {
    static const std::pair<std::string_view, const char*> titles[] = {
        {"Transform", "Place, turn and scale"},
        {"Model", "Model"},
        {"Light", "Light"},
        {"MstsLink", "Its place in the MSTS original"},
        {"EditorState", "In the editor"},
        {"Prefab", "Prefab"},
        {"MstsObject", "MSTS world object"},
        {"MstsTrackItems", "Its items of the track"},
        {"MstsSignal", "MSTS signal"},
        {"TrackSignal", "Signal"},
        {"MstsTransfer", "MSTS transfer (a decal)"},
        {"Forest", "Forest"},
        {"Block", "Figure"},
        {"MstsLevelCrossing", "MSTS level crossing"},
        {"MstsCarSpawner", "MSTS car spawner"},
        {"MstsSpeedPost", "MSTS speed post"},
        {"MstsPickup", "MSTS pickup"},
        {"MstsDyntrack", "MSTS dynamic track"},
        {"Route", "Route"},
        {"RouteAnchor", "Place on the globe"},
        {"MstsWorldFile", "The .w file's other blocks"},
        {"TrackAlignment", "Drawn track"},
        {"TrackFormula", "Track by formulas"},
        {"TrackBundle", "Line of several tracks"},
        {"TrackPiece", "Track piece"},
        {"TrackAttachment", "Its place on the track"},
    };
    for (const auto& [key, title] : titles)
        if (key == name) return tr(title);
    return std::string(name);
}

namespace {

// The component types' icons, the ones that say most of an object first:
// a card's in the Inspector, an object's in the Hierarchy.
constexpr std::pair<std::string_view, look::Icon> component_icons[] = {
    {"Prefab", look::Icon::prefab},
    {"TrackSignal", look::Icon::signal},
    {"MstsSignal", look::Icon::signal},
    {"TrackSpeedPost", look::Icon::speed_post},
    {"TrackTrainPath", look::Icon::train},
    {"MstsSpeedPost", look::Icon::speed_post},
    {"TrackLevelCrossing", look::Icon::crossing},
    {"MstsLevelCrossing", look::Icon::crossing},
    {"TrackPlatformBody", look::Icon::pin},
    {"TrackFence", look::Icon::pin},
    {"TrackPlatform", look::Icon::pin},
    {"TrackRoad", look::Icon::road},
    {"TrackSiding", look::Icon::pin},
    {"TrackPiece", look::Icon::track},
    {"TrackAlignment", look::Icon::track},
    {"TrackBundle", look::Icon::track},
    {"MstsDyntrack", look::Icon::track},
    {"Light", look::Icon::light},
    {"ModelLamp", look::Icon::light},
    {"Forest", look::Icon::tree},
    {"MstsTransfer", look::Icon::image},
    {"MstsCarSpawner", look::Icon::train},
    {"MstsPickup", look::Icon::package},
    {"Model", look::Icon::cube},
    {"Block", look::Icon::cube},
    // Not what an object is: a card's only.
    {"Transform", look::Icon::move},
    {"TrackAttachment", look::Icon::pin},
    {"MstsObject", look::Icon::object},
    {"MstsTrackItems", look::Icon::pin},
    {"MstsLink", look::Icon::pin},
    {"EditorState", look::Icon::eye},
    {"Route", look::Icon::globe},
    {"RouteAnchor", look::Icon::globe},
    {"MstsWorldFile", look::Icon::file},
};
constexpr std::size_t object_icons = 25; // the first ones: what an object is

look::Icon component_icon(const std::string_view name) {
    for (const auto& [key, icon] : component_icons)
        if (key == name) return icon;
    return look::Icon::sliders;
}

// What an object is, by its components: a group or an empty one without them.
look::Icon object_icon(const scene::Object& object) {
    if (const auto* block = object.get<scene::Block>()) {
        const auto figure = scene::figure_of(*block);
        if (!figure) return look::Icon::block;
        switch (*figure) {
        case scene::Figure::box: return look::Icon::cube;
        case scene::Figure::plane: return look::Icon::plane;
        case scene::Figure::wedge: return look::Icon::wedge;
        case scene::Figure::cylinder: return look::Icon::cylinder;
        case scene::Figure::ball: return look::Icon::ball;
        }
    }
    std::size_t best = object_icons;
    for (const auto& component : object.components()) {
        const auto name = component->type_name();
        for (std::size_t i = 0; i < best; ++i)
            if (component_icons[i].first == name) best = i;
    }
    if (best < object_icons) return component_icons[best].second;
    return object.children().empty() ? look::Icon::object : look::Icon::folder;
}

look::Icon scene_icon(const SceneKey& key) {
    return key.prefab ? look::Icon::prefab : key.track ? look::Icon::track : key.route ? look::Icon::globe : look::Icon::tile;
}

bool model_file(const std::string& path) { return assets::model_file(path) != assets::ModelFile::none; }

} // namespace

std::string ObjectsEditor::tile_label(const SceneKey& key) const {
    if (key.prefab) return trf("Prefab: %s", scene::prefab_name(world_.prefab_path(key)).c_str());
    if (key.track) return tr("The track scene");
    if (key.route) return tr("The route's scene");
    return trf("Tile %d, %d", key.tile_x, key.tile_z);
}

// The objects' keys as MCP gives and takes them.
json5::Value ObjectsEditor::key_value(const ObjectKey& key) const {
    std::vector<std::pair<std::string, json5::Value>> members;
    if (key.scene.prefab) members.emplace_back("prefab", mcp::string_value(world_.prefab_path(key.scene)));
    else if (key.scene.track) members.emplace_back("track", mcp::boolean_value(true));
    else if (!key.scene.route) {
        members.emplace_back("tile_x", mcp::number_value(key.scene.tile_x));
        members.emplace_back("tile_z", mcp::number_value(key.scene.tile_z));
    }
    members.emplace_back("id", mcp::number_value(static_cast<double>(key.id)));
    return mcp::object_value(std::move(members));
}

std::optional<ObjectKey> ObjectsEditor::key_of(const json5::Value& args) {
    const auto* id = args.find("id");
    if (!id || !id->is_number()) return std::nullopt;
    const auto* x = args.find("tile_x");
    const auto* z = args.find("tile_z");
    SceneKey scene{.route = true};
    if (const auto* prefab = args.find("prefab"); prefab && prefab->is_string() && scene::prefab_file(prefab->string)) scene = world_.prefab_scene(prefab->string);
    else if (const auto* track = args.find("track"); track && track->is_boolean() && track->boolean) scene = SceneKey::track_scene();
    else if (x && z && x->is_number() && z->is_number()) scene = SceneKey::tile(static_cast<std::int32_t>(x->number), static_cast<std::int32_t>(z->number));
    return ObjectKey{scene, static_cast<scene::ObjectId>(id->number)};
}

namespace {

double number_of(const json5::Value* value, const double fallback) {
    return value && value->is_number() ? value->number : fallback;
}

} // namespace

// The gizmo's drag: the objects moved, each one's matrix at its start.
struct ObjectsEditor::Gesture {
    std::vector<std::pair<ObjectKey, glm::mat4>> start;
    std::map<ObjectKey, scene::BlockShape> blocks; // the Scale tool's: the figures among them
    glm::mat4 pivot{1.0f};
    bool track = false;  // the track scene's among them (TrackMove has those)
    glm::mat4 now{1.0f}; // the pivot as dragged so far (a turn comes in each frame's part)
    std::vector<ObjectKey> copied; // Shift: what was chosen, its copies are dragged
    ImGuizmo::OPERATION operation = ImGuizmo::TRANSLATE;
};

ObjectsEditor::ObjectsEditor() = default;
ObjectsEditor::~ObjectsEditor() = default;

void ObjectsEditor::update(const ObjectsFrame& frame) {
    frame_ = frame;
    has_mouse_ = false;
    prefab_reading_ = 0.0;
    // The models' lamps from the game, before a scene is read.
    if (!lamps_wired_ && frame.bridge && frame.bridge->model_lamps) {
        world_.set_lamps(frame.bridge->model_lamps, frame.bridge->set_model_lamps);
        lamps_wired_ = true;
    }
    const auto& content = frame.frame ? frame.frame->route_content : nullptr;
    if (!frame.project || !content) {
        if (world_.active()) world_.detach();
        tried_content_ = nullptr;
        why_ = frame.project ? (frame.frame && frame.frame->loading ? std::string() : std::string(tr("no route is shown"))) : std::string();
        return;
    }
    const auto project_root = std::string(reinterpret_cast<const char*>(frame.project->root.u8string().c_str()));
    if (world_.active() && world_.content() == content.get() && tried_project_ == project_root) {
        why_.clear();
    } else if (tried_content_ != content.get() || tried_project_ != project_root) {
        tried_content_ = content.get();
        tried_project_ = project_root;
        if (world_.attach(*frame.project, content, why_)) why_.clear();
    }
    // The chosen model's lamps as the game has them (the Model window may
    // have changed them), now and then.
    if (world_.active() && ImGui::GetFrameCount() % 15 == 0)
        if (const auto active = world_.active_choice())
            if (const auto* object = world_.find(*active)) {
                const auto* holder = object->get<scene::ModelLamp>() ? object->parent() : object;
                if (const auto* model = holder ? holder->get<scene::Model>() : nullptr) world_.reread_lamps(model->file.path);
            }
    // A prefab changed: its copies near the camera follow. Played: closed,
    // the game has its copy as it is.
    if (world_.active() && frame.frame->edit_camera.valid) {
        const auto [x, z] = camera_tile();
        world_.set_view(x, z);
    }
    if (frame.frame->session)
        while (world_.open_prefab()) world_.close_prefab();
    // A dragged model gone from over the picture: its object too.
    if (ghost_ && ghost_frame_ < ImGui::GetFrameCount() - 1) {
        world_.cancel();
        ghost_.reset();
    }
}

std::string ObjectsEditor::why_off() const {
    return world_.active() ? std::string() : why_;
}

std::string ObjectsEditor::status() const {
    if (!world_.active()) return why_.empty() ? std::string() : trf("objects: %s", why_.c_str());
    const auto unsaved = world_.unsaved().size();
    std::string text = world_.choice().empty() ? std::string(tr("objects: nothing chosen")) : trf("objects: %zu chosen", world_.choice().size());
    if (unsaved > 0) text += "  " + trf("(%zu scenes unsaved, Ctrl+S)", unsaved);
    if (const auto lamps = world_.unsaved_models().size(); lamps > 0) text += "  " + trf("(the lamps of %zu models unsaved, Ctrl+S)", lamps);
    if (const auto tiles = also_unsaved_ ? also_unsaved_() : 0; tiles > 0) text += "  " + trf("(%zu tiles unsaved, Ctrl+S)", tiles);
    if (signalling_unsaved_ && signalling_unsaved_()) text += "  " + std::string(tr("(the signalling unsaved, Ctrl+S)"));
    return text;
}

// Scene space (the viewer's: metres from the Edit camera's origin)

glm::vec3 ObjectsEditor::to_scene(const RoutePose& pose) const {
    const auto& origin = frame_.frame->edit_camera.origin;
    return {static_cast<float>((pose.tile_x - origin.tile_x) * tile_size + pose.position.x - origin.x),
            static_cast<float>(pose.position.y - origin.y),
            static_cast<float>((pose.tile_z - origin.tile_z) * tile_size + pose.position.z - origin.z)};
}

void ObjectsEditor::choose_all() {
    if (!world_.active()) return;
    if (!world_.choice().empty()) return world_.choose_all();
    const auto [x, z] = camera_tile();
    world_.choose_all(world_.open_prefab().value_or(SceneKey::tile(x, z)));
}

std::pair<std::int32_t, std::int32_t> ObjectsEditor::camera_tile() const {
    const auto& camera = frame_.frame->edit_camera;
    const auto off = [](const double metres) { return static_cast<std::int32_t>(std::floor((metres + tile_size * 0.5) / tile_size)); };
    return {camera.origin.tile_x + off(camera.origin.x + camera.eye.x), camera.origin.tile_z + off(camera.origin.z + camera.eye.z)};
}

std::optional<glm::mat4> ObjectsEditor::scene_matrix(const ObjectKey& key) {
    const auto pose = world_.route_pose(key);
    if (!pose) return std::nullopt;
    glm::mat4 m = glm::mat4_cast(pose->rotation);
    m[0] *= pose->scale.x;
    m[1] *= pose->scale.y;
    m[2] *= pose->scale.z;
    m[3] = glm::vec4{to_scene(*pose), 1.0f};
    return m;
}

std::optional<RoutePose> ObjectsEditor::pose_from_scene(const glm::mat4& m) const {
    const auto& origin = frame_.frame->edit_camera.origin;
    RoutePose pose;
    pose.tile_x = origin.tile_x;
    pose.tile_z = origin.tile_z;
    pose.position = glm::dvec3{origin.x + m[3].x, origin.y + m[3].y, origin.z + m[3].z};
    glm::mat3 r{m};
    for (int k = 0; k < 3; ++k) {
        pose.scale[k] = glm::length(r[k]);
        if (pose.scale[k] < 1e-6f) return std::nullopt;
        r[k] /= pose.scale[k];
    }
    pose.rotation = glm::normalize(glm::quat_cast(r));
    return normalised(pose);
}

std::optional<RoutePose> ObjectsEditor::view_centre() const {
    if (!frame_.bridge || !frame_.bridge->ground_under) return std::nullopt;
    const auto hit = frame_.bridge->ground_under(0.5f, 0.5f);
    if (!hit) return std::nullopt;
    RoutePose pose;
    pose.tile_x = hit->place.tile_x;
    pose.tile_z = hit->place.tile_z;
    pose.position = {hit->place.x, hit->place.y, hit->place.z};
    return normalised(pose);
}

std::optional<RoutePose> ObjectsEditor::under_cursor() const {
    if (!frame_.bridge || !frame_.bridge->ground_under) return std::nullopt;
    const auto view = ui::game_view();
    if (view.size.x <= 0.0f || view.size.y <= 0.0f) return std::nullopt;
    const auto mouse = ImGui::GetIO().MousePos;
    const float x = (mouse.x - view.pos.x) / view.size.x, y = (mouse.y - view.pos.y) / view.size.y;
    if (x < 0.0f || y < 0.0f || x > 1.0f || y > 1.0f) return std::nullopt;
    const auto hit = frame_.bridge->ground_under(x, y);
    if (!hit) return std::nullopt;
    RoutePose pose;
    pose.tile_x = hit->place.tile_x;
    pose.tile_z = hit->place.tile_z;
    pose.position = {hit->place.x, hit->place.y, hit->place.z};
    return normalised(pose);
}

// What may move: the chosen objects not fixed, none under another chosen one.
std::vector<ObjectKey> ObjectsEditor::movable() {
    std::vector<ObjectKey> out;
    const auto& choice = world_.choice();
    for (const auto& key : choice) {
        // (Track has no size of its own to scale.)
        if ((key.scene.route && !(key.scene.track && track_move_ && frame_.tool != Tool::scale)) || !world_.why_fixed(key).empty()) continue;
        auto* object = world_.find(key);
        if (!object || (key.scene.track && !TrackMove::takes(*object))) continue;
        bool under = false;
        for (const scene::Object* up = object->parent(); up; up = up->parent())
            if (world_.chosen({key.scene, up->id()})) under = true;
        if (!under) out.push_back(key);
    }
    return track_move_ ? TrackMove::moved_of(world_, out) : out;
}

// Where the gizmo stands for one: a track where it is seen, along it.
std::optional<glm::mat4> ObjectsEditor::gizmo_place(const ObjectKey& key) {
    if (key.scene.track && track_move_)
        if (const auto at = track_move_->handle(world_, key, frame_.frame->edit_camera, frame_.snap->pivot == PivotMode::centre)) {
            auto m = glm::mat4_cast(glm::angleAxis(static_cast<float>(at->heading), glm::vec3{0.0f, 1.0f, 0.0f}));
            m[3] = glm::vec4{glm::vec3{at->position - objects_common::route_metres(frame_.frame->edit_camera.origin)}, 1.0f};
            return m;
        }
    return scene_matrix(key);
}

// The Edit picture

void ObjectsEditor::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered) {
    if (!world_.active() || frame_.tab != Tab::edit || !frame_.frame || !frame_.frame->edit_camera.valid) return;
    const auto& io = ImGui::GetIO();
    const ImGuiID picture = ImGui::GetItemID();
    // A model or a prefab dragged from the Assets window: its object follows
    // the ground under the cursor, made with the first frame over the picture.
    if (ImGui::BeginDragDropTarget()) {
        constexpr ImGuiDragDropFlags at_once = ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect;
        const auto* payload = ImGui::AcceptDragDropPayload("OPENRTS_ASSET", at_once);
        if (!payload) payload = ImGui::AcceptDragDropPayload("OPENRTS_PREFAB", at_once);
        if (payload) {
            const std::string file(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
            const bool prefab = scene::prefab_file(file);
            if (prefab || model_file(file)) {
                ghost_frame_ = ImGui::GetFrameCount();
                has_mouse_ = true;
                if (const auto at = under_cursor()) {
                    if (ghost_ && ghost_file_ != file) {
                        world_.cancel();
                        ghost_.reset();
                    }
                    if (!ghost_ && !world_.stepping()) {
                        std::string error;
                        const auto slash = file.find_last_of("/\\");
                        ghost_ = prefab ? world_.create_prefab_copy(file, *at, {}, error, false)
                                        : world_.create_model(file, *at, slash == std::string::npos ? file : file.substr(slash + 1), error, false);
                        ghost_file_ = file;
                        if (!ghost_ && !error.empty()) ImGui::SetTooltip("%s", error.c_str());
                    } else if (ghost_) {
                        world_.set_route_pose(*ghost_, *at);
                    }
                }
                if (payload->IsDelivery() && ghost_) {
                    // Into the tile it stands in (commit), chosen.
                    world_.commit(prefab ? tr("Place a prefab") : tr("Place a model"));
                    auto made = *ghost_;
                    if (const auto it = world_.moved().find(made); it != world_.moved().end()) made = it->second;
                    world_.choose(std::span(&made, 1));
                    ghost_.reset();
                }
            }
        }
        ImGui::EndDragDropTarget();
    }

    // (ImGuizmo's frame is begun once, by the viewer: begun again here it
    // forgot that the pointer is over a gizmo, this one or a car's.)
    // (One figure's size is changed by its own handles.)
    const bool gizmo_tool = frame_.tool == Tool::move || frame_.tool == Tool::rotate
                            || (frame_.tool == Tool::scale && !(figures_.has_handles && figures_.has_handles() && !gesture_));
    gizmo_over_ = false;
    if (gizmo_tool) draw_gizmo(pos, size, picture);
    const bool gizmo_mouse = gizmo_tool && (gizmo_over_ || (gesture_ && !gesture_->start.empty()));
    has_mouse_ = has_mouse_ || gizmo_mouse || boxing_;

    // A click chooses what it meets, a drag a box (the GPU's ids); Alt
    // turns the view round, the right button flies it.
    // (The Ground tool's clicks are its brushes'.)
    // (The Track tool's are its pieces' and points'.)
    // (The Track objects tool's place and drag signals.)
    // (The Fill tool's are its brush's strokes and its rows' points.)
    // (The Block tool's draw a block and hold its faces and corners.)
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt && !gizmo_mouse && !ghost_ && frame_.tool != Tool::terrain
        && frame_.tool != Tool::track && frame_.tool != Tool::track_objects && frame_.tool != Tool::fill && frame_.tool != Tool::block)
        press_ = io.MousePos;
    if (press_) {
        const ImVec2 d{io.MousePos.x - press_->x, io.MousePos.y - press_->y};
        if (!boxing_ && d.x * d.x + d.y * d.y > 25.0f) boxing_ = true;
        if (boxing_) {
            auto* list = ImGui::GetWindowDrawList();
            const ImVec2 a{(std::min)(press_->x, io.MousePos.x), (std::min)(press_->y, io.MousePos.y)};
            const ImVec2 b{(std::max)(press_->x, io.MousePos.x), (std::max)(press_->y, io.MousePos.y)};
            list->AddRectFilled(a, b, IM_COL32(80, 160, 255, 40));
            list->AddRect(a, b, IM_COL32(80, 160, 255, 220), 0.0f, 0, 1.5f);
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const auto mode = io.KeyCtrl ? ChooseMode::toggle : io.KeyShift ? ChooseMode::add : ChooseMode::replace;
            float x0, y0, x1, y1;
            const bool box = boxing_;
            if (box) {
                x0 = ((std::min)(press_->x, io.MousePos.x) - pos.x) / size.x;
                x1 = ((std::max)(press_->x, io.MousePos.x) - pos.x) / size.x;
                y0 = ((std::min)(press_->y, io.MousePos.y) - pos.y) / size.y;
                y1 = ((std::max)(press_->y, io.MousePos.y) - pos.y) / size.y;
            } else {
                // A few pixels round the point: the nearest id there.
                const float rx = 4.0f / size.x, ry = 4.0f / size.y;
                const float cx = (press_->x - pos.x) / size.x, cy = (press_->y - pos.y) / size.y;
                x0 = cx - rx, x1 = cx + rx, y0 = cy - ry, y1 = cy + ry;
            }
            press_.reset();
            boxing_ = false;
            if (frame_.bridge && frame_.bridge->pick) {
                const int serial = ++pick_serial_;
                frame_.bridge->pick(x0, y0, x1, y1, [this, mode, box, serial, x = (x0 + x1) * 0.5f, y = (y0 + y1) * 0.5f](const PickResult& result) {
                    if (serial != pick_serial_) return; // a later one asked
                    const auto before = world_.choice().size() == 1 ? world_.active_choice() : std::nullopt;
                    choose_picked(result, mode, box);
                    if (before && !box && mode == ChooseMode::replace && world_.choice().size() == 1 && world_.active_choice() == before && figures_.clicked_again)
                        figures_.clicked_again(*before, x, y);
                });
            }
        }
    }
}

void ObjectsEditor::pick_and_choose(const float x0, const float y0, const float x1, const float y1, const ChooseMode mode, const bool box,
                                    std::function<void(const std::string&)> then) {
    if (!frame_.bridge || !frame_.bridge->pick) {
        if (then) then("no pick here");
        return;
    }
    const int serial = ++pick_serial_;
    frame_.bridge->pick(x0, y0, x1, y1, [this, mode, box, serial, then = std::move(then)](const PickResult& result) {
        if (serial == pick_serial_) choose_picked(result, mode, box);
        if (!then) return;
        std::vector<json5::Value> chosen;
        for (const auto& key : world_.choice()) chosen.push_back(key_value(key));
        then(result.done ? json5::write(mcp::array_value(std::move(chosen)), {.strict = true}) : std::string("the pick was not drawn (the route still loading?)"));
    });
}

void ObjectsEditor::choose_picked(const PickResult& result, const ChooseMode mode, const bool box) {
    if (!result.done || !world_.active()) return;
    std::vector<ObjectKey> keys;
    std::set<ObjectKey> seen;
    for (const auto& hit : result.objects) {
        auto key = world_.by_uid(hit.tile_x, hit.tile_z, hit.uid);
        if (key) key = picked(*key, box || mode != ChooseMode::replace);
        if (!key || world_.locked(*key)) continue; // a locked one is not chosen in the picture
        if (seen.insert(*key).second) keys.push_back(*key);
        if (!box) break;
    }
    if (keys.empty()) {
        if (mode == ChooseMode::replace) world_.choose_none();
        return;
    }
    world_.choose(keys, mode);
    scroll_to_ = world_.active_choice();
}

void ObjectsEditor::draw_gizmo(const ImVec2 pos, const ImVec2 size, const ImGuiID picture) {
    const auto& camera = frame_.frame->edit_camera;
    const auto& io = ImGui::GetIO();
    const auto& snap = *frame_.snap;
    ImGuizmo::SetOrthographic(false);
    ImGuizmo::SetDrawlist();
    ImGuizmo::SetRect(pos.x, pos.y, size.x, size.y);
    ImGuizmo::OPERATION operation = frame_.tool == Tool::move ? ImGuizmo::TRANSLATE
                                    : frame_.tool == Tool::rotate ? ImGuizmo::OPERATION(ImGuizmo::ROTATE_X | ImGuizmo::ROTATE_Y | ImGuizmo::ROTATE_Z)
                                                                  : ImGuizmo::SCALE;
    if (gesture_) operation = gesture_->operation;
    // The gizmo's place: the active object's, or the chosen ones' centre.
    if (!gesture_) {
        const auto keys = movable();
        if (keys.empty()) return;
        glm::mat4 pivot{1.0f};
        const auto active = world_.active_choice();
        const ObjectKey lead = active && std::find(keys.begin(), keys.end(), *active) != keys.end() ? *active : keys.back();
        const auto lead_matrix = gizmo_place(lead);
        if (!lead_matrix) return;
        // Without its scale: the gizmo's handles keep their size.
        for (int k = 0; k < 3; ++k) pivot[k] = glm::vec4{glm::normalize(glm::vec3{(*lead_matrix)[k]}), 0.0f};
        pivot[3] = (*lead_matrix)[3];
        if (snap.pivot == PivotMode::centre && keys.size() > 1) {
            glm::vec3 centre{0.0f};
            for (const auto& key : keys)
                if (const auto m = gizmo_place(key)) centre += glm::vec3{(*m)[3]};
            pivot[3] = glm::vec4{centre / static_cast<float>(keys.size()), 1.0f};
        }
        if (snap.space == Space::world && operation != ImGuizmo::SCALE) {
            const glm::vec4 at = pivot[3];
            pivot = glm::mat4{1.0f};
            pivot[3] = at;
        }
        // Track turns about the vertical alone.
        if (frame_.tool == Tool::rotate && std::any_of(keys.begin(), keys.end(), [](const ObjectKey& key) { return key.scene.track; }))
            operation = ImGuizmo::ROTATE_Y;
        gesture_ = std::make_unique<Gesture>();
        gesture_->pivot = gesture_->now = pivot;
        gesture_->operation = operation;
        gesture_->start.clear();
        // Not yet a drag: kept only for this frame (start filled when it begins).
    }
    const glm::mat4 projection = glm::perspective(camera.fov, camera.aspect, 0.05f, 10000.0f);
    glm::mat4 view = camera.view;
    // Ctrl turns the snapping round (on: off, off: on).
    const bool snapping = snap.on != io.KeyCtrl;
    const float steps[3] = {operation == ImGuizmo::TRANSLATE ? snap.move : operation == ImGuizmo::SCALE ? snap.scale : snap.rotate,
                            operation == ImGuizmo::TRANSLATE ? snap.move : operation == ImGuizmo::SCALE ? snap.scale : snap.rotate,
                            operation == ImGuizmo::TRANSLATE ? snap.move : operation == ImGuizmo::SCALE ? snap.scale : snap.rotate};
    const bool was_using = !gesture_->start.empty();
    glm::mat4& place = gesture_->now;
    // The left button is the view's with Alt, and while another turns it.
    const bool views = io.KeyAlt || ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsMouseDown(ImGuiMouseButton_Middle);
    ImGuizmo::PushID(0x0b1ec7);
    {
        const PictureAside aside(views ? 0 : picture);
        // A drag goes on over the other windows too.
        ImGuizmo::SetAlternativeWindow(was_using ? ImGui::GetCurrentContext()->HoveredWindow : nullptr);
        ImGuizmo::Manipulate(&view[0][0], &projection[0][0], operation, snap.space == Space::world ? ImGuizmo::WORLD : ImGuizmo::LOCAL,
                             &place[0][0], nullptr, snapping ? steps : nullptr);
        ImGuizmo::SetAlternativeWindow(nullptr);
    }
    // Let go where ImGuizmo does not look (a ring, outside every window).
    if (ImGuizmo::IsUsing() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        ImGuizmo::Enable(false);
        ImGuizmo::Enable(true);
    }
    const bool using_now = ImGuizmo::IsUsing();
    gizmo_over_ = using_now || (!views && ImGuizmo::IsOver(operation));
    ImGuizmo::PopID();
    if (!using_now) {
        if (was_using && !gizmo_cancelled_) {
            if (track_move_ && track_move_->going())
                if (const auto ends = track_move_->finish(world_); ends.parted + ends.joined > 0)
                    ui::look::toast(ends.parted > 0 ? ui::look::Icon::warning : ui::look::Icon::check, TrackMove::words(ends),
                                    ends.parted > 0 ? ui::look::Tone::warn : ui::look::Tone::good, 4.0f, "track_joints");
            world_.commit(!gesture_->copied.empty() ? tr("Duplicate") : operation == ImGuizmo::TRANSLATE ? tr("Move") : operation == ImGuizmo::SCALE ? tr("Scale") : tr("Turn"));
            scroll_to_ = world_.active_choice();
        }
        gizmo_cancelled_ = false;
        gesture_.reset();
        if (track_move_) track_move_->drop();
        return;
    }
    if (gizmo_cancelled_) return;
    if (!was_using) {
        // The drag begins: Shift copies first, the copies move.
        if (io.KeyShift) {
            const std::vector<ObjectKey> chosen(world_.choice().begin(), world_.choice().end());
            if (!world_.duplicate(movable(), false).empty()) gesture_->copied = chosen;
        }
        const auto keys = movable();
        gesture_->track = track_move_ && track_move_->begin(world_, keys);
        for (const auto& key : keys) {
            const auto m = scene_matrix(key);
            if (!m) continue;
            if (!key.scene.track) world_.touch_tree(key);
            gesture_->start.emplace_back(key, *m);
            if (const auto* block = operation == ImGuizmo::SCALE ? world_.find(key)->get<scene::Block>() : nullptr) gesture_->blocks.emplace(key, *block);
        }
        if (gesture_->start.empty()) {
            gizmo_cancelled_ = true;
            return;
        }
    }
    // The whole change since the start, applied to each from its start.
    glm::mat4 change = place * glm::inverse(gesture_->pivot);
    // Track in the route's metres, exactly; the others then as it went.
    if (gesture_->track) {
        const glm::dvec3 origin = objects_common::route_metres(camera.origin);
        const glm::dvec3 from{gesture_->pivot[3]}, to{place[3]};
        const glm::dvec3 way = glm::dvec3{glm::vec3{change * glm::vec4{0.0f, 0.0f, 1.0f, 0.0f}}};
        // (To a tenth of a millimetre: the gizmo's floats are not the numbers meant.)
        const TrackMove::Motion wanted{from + origin, glm::round((to - from) * 1e4) / 1e4, operation == ImGuizmo::TRANSLATE ? 0.0 : std::atan2(way.x, way.z)};
        const double metres_a_pixel = glm::length(glm::dvec3{to} - glm::dvec3{camera.eye}) * 2.0 * std::tan(camera.fov * 0.5) / size.y;
        const auto done = track_move_->put(world_, wanted, io.KeyCtrl ? std::nullopt : std::optional(metres_a_pixel));
        change = glm::mat4_cast(glm::angleAxis(static_cast<float>(done.turn), glm::vec3{0.0f, 1.0f, 0.0f}));
        const glm::vec3 about{from};
        change[3] = glm::vec4{about + glm::vec3{done.by} - glm::vec3{change * glm::vec4{about, 0.0f}}, 1.0f};
        track_move_->draw(camera, pos, size);
    }
    for (const auto& [key, start] : gesture_->start) {
        if (key.scene.track) continue;
        glm::mat4 m = change * start;
        if (operation == ImGuizmo::SCALE && snap.space == Space::local) {
            // Scaled in its own axes: the pivot's scale on each.
            glm::vec3 factor;
            for (int k = 0; k < 3; ++k) factor[k] = glm::length(glm::vec3{place[k]}) / (std::max)(glm::length(glm::vec3{gesture_->pivot[k]}), 1e-6f);
            m = start;
            const glm::vec3 centre{gesture_->pivot[3]};
            m[3] = glm::vec4{centre + (glm::vec3{start[3]} - centre) * factor, 1.0f};
            for (int k = 0; k < 3; ++k) m[k] = start[k] * factor[k];
        }
        auto pose = pose_from_scene(m);
        if (!pose) continue;
        // A figure has no scale: its size changes, its pictures stay as large.
        if (const auto block = gesture_->blocks.find(key); block != gesture_->blocks.end()) {
            const auto was = pose_from_scene(start);
            if (!was) continue;
            glm::dvec3 factor;
            for (int k = 0; k < 3; ++k) factor[k] = std::clamp(static_cast<double>(pose->scale[k] / was->scale[k]), 1e-3, 1e3);
            auto shape = block->second;
            const auto size = scene::block_geometry(shape).size();
            for (int k = 0; k < 3; ++k) factor[k] = (std::max)(factor[k], size[k] > 0.0 ? 0.01 / size[k] : 1.0);
            scene::scale_block(shape, glm::dvec3{0.0}, factor, true);
            static_cast<scene::BlockShape&>(*world_.find(key)->get<scene::Block>()) = std::move(shape);
            pose->scale = was->scale;
            pose->rotation = was->rotation;
            world_.changed(key.scene);
        }
        // Onto a surface (moving only): the ground under it, along its
        // normal, or the nearest track.
        if (operation == ImGuizmo::TRANSLATE && snap.surface != SurfaceSnap::none && frame_.bridge) {
            if (snap.surface == SurfaceSnap::track && frame_.bridge->track_near) {
                if (const auto hit = frame_.bridge->track_near(route_of(*pose), 25.0)) {
                    pose->tile_x = hit->place.tile_x;
                    pose->tile_z = hit->place.tile_z;
                    pose->position = {hit->place.x, hit->place.y, hit->place.z};
                    // Its z along the track (heading from north towards east).
                    pose->rotation = glm::angleAxis(hit->heading, glm::vec3{0.0f, 1.0f, 0.0f});
                    *pose = normalised(*pose);
                }
            } else if (frame_.bridge->ground_at) {
                if (const auto hit = frame_.bridge->ground_at(route_of(*pose))) {
                    pose->position.y = hit->place.y;
                    if (snap.surface == SurfaceSnap::ground_normal) {
                        // Its up the ground's normal, its heading kept.
                        const glm::vec3 up = glm::normalize(hit->normal);
                        const glm::vec3 old_up = pose->rotation * glm::vec3{0.0f, 1.0f, 0.0f};
                        pose->rotation = glm::normalize(glm::quat(glm::normalize(old_up), up) * pose->rotation);
                    }
                }
            }
        }
        world_.set_route_pose(key, *pose);
    }
}

// The windows

void ObjectsEditor::begin_rename(const ObjectKey& key) {
    auto* object = world_.find(key);
    if (!object) return;
    rename_ = key;
    std::snprintf(rename_text_, sizeof rename_text_, "%s", object->name.c_str());
    rename_focus_ = true;
}

void ObjectsEditor::object_menu(const SceneKey& scene_key, scene::Object* object) {
    const auto& choice = world_.choice();
    const bool any = !choice.empty();
    // Done when the windows are drawn, on what is chosen now.
    const auto later = [&](std::function<void(const std::vector<ObjectKey>&)> work) {
        after_windows_ = [work = std::move(work), keys = std::vector<ObjectKey>(choice.begin(), choice.end())] { work(keys); };
    };
    if (object) {
        const ObjectKey key{scene_key, object->id()};
        if (ImGui::MenuItem(tr("Rename"), "F2")) begin_rename(key);
        if (ImGui::MenuItem(tr("To it"), "F")) focus();
    }
    if (ImGui::MenuItem(tr("Duplicate"), "Ctrl+D", false, any)) later([this](const auto& keys) { world_.duplicate(keys); });
    if (ImGui::MenuItem(tr("Delete"), "Delete", false, any)) later([this](const auto& keys) { world_.destroy(keys); });
    if (ImGui::MenuItem(tr("Copy"), "Ctrl+C", false, any)) copy_choice();
    if (ImGui::MenuItem(tr("Paste"), "Ctrl+V")) later([this](const auto&) { paste(false); });
    if (ImGui::MenuItem(tr("Group"), "Ctrl+G", false, any)) later([this](const auto& keys) { world_.group(keys); });
    if (const auto of = object ? prefab_of({scene_key, object->id()}) : std::nullopt)
        if (ImGui::MenuItem(tr("Open the prefab"))) later([this, of = *of](const auto&) { open_here(of.first, of.second); });
    if (object && object->get<scene::Prefab>() && !object->get<scene::PrefabPart>())
        if (ImGui::MenuItem(tr("Take apart into objects"))) later([this](const auto& keys) { world_.take_apart(keys); });
    if (!object || !object->get<scene::PrefabPart>())
        if (ImGui::MenuItem(tr("Make a prefab..."), nullptr, false, any)) ask_prefab();
    ImGui::Separator();
    bool all_hidden = any, all_locked = any;
    for (const auto& key : choice) {
        all_hidden = all_hidden && world_.hidden(key);
        all_locked = all_locked && world_.locked(key);
    }
    if (ImGui::MenuItem(all_hidden ? tr("Show in the editor") : tr("Hide in the editor"), "Ctrl+H", false, any))
        later([this, all_hidden](const auto& keys) { world_.set_hidden(keys, !all_hidden); });
    if (ImGui::MenuItem(all_locked ? tr("Unlock") : tr("Lock"), "Ctrl+L", false, any))
        later([this, all_locked](const auto& keys) { world_.set_locked(keys, !all_locked); });
    ImGui::Separator();
    if (ImGui::MenuItem(tr("Choose the same models"), nullptr, false, any)) world_.choose_same_model();
    if (ImGui::MenuItem(any ? tr("Choose all in these scenes") : tr("Choose all in the camera's tile"), "Ctrl+A")) choose_all();
    std::optional<ObjectKey> parent;
    if (object) parent = ObjectKey{scene_key, object->id()};
    create_items(scene_key, parent);
}

void ObjectsEditor::create_menu() {
    const auto [x, z] = camera_tile();
    create_items(world_.open_prefab().value_or(SceneKey::tile(x, z)), std::nullopt);
}

// A new one: under `parent`, else where the view's centre meets the ground
// (in that tile); a figure where the mouse puts it.
void ObjectsEditor::create_items(const SceneKey& scene_key, const std::optional<ObjectKey>& parent) {
    const auto new_place = [&] {
        if (const auto centre = view_centre()) return *centre;
        if (const auto open = scene_key.prefab ? world_.open_prefab_place() : std::nullopt) return *open;
        return RoutePose{.tile_x = scene_key.tile_x, .tile_z = scene_key.tile_z};
    };
    if (figures_.menu && ImGui::BeginMenu(look::label(look::Icon::cube, tr("Figure")).c_str())) {
        (void)figures_.menu();
        ImGui::EndMenu();
    }
    // Done when the windows are drawn.
    if (ImGui::MenuItem(look::label(look::Icon::object, tr("Make an empty object")).c_str()))
        after_windows_ = [this, parent, at = new_place()] { world_.create_empty(at, tr("Object"), parent); };
    if (ImGui::MenuItem(look::label(look::Icon::light, tr("Make a light")).c_str()))
        after_windows_ = [this, parent, at = new_place()] {
            const auto made = world_.create_empty(at, tr("Light"), parent);
            if (auto* o = made ? world_.find(*made) : nullptr) {
                world_.touch(*made);
                o->add<scene::Light>();
                if (parent) o->transform().position = {0.0, 2.0, 0.0};
                world_.changed(made->scene);
                world_.commit(tr("Make a light"));
            }
        };
}

void ObjectsEditor::tree_node(const SceneKey& scene_key, scene::Object& object, const std::string& filter) {
    const ObjectKey key{scene_key, object.id()};
    const auto children = object.children();
    ImGui::PushID(static_cast<int>(object.id() & 0x7fffffff));
    const bool to_open = scroll_to_ && scroll_to_->scene == scene_key && std::find(scroll_way_.begin(), scroll_way_.end(), object.id()) != scroll_way_.end();
    // Closed and out of sight: the room of its line alone (thousands of
    // objects in a tile).
    if (!to_open && !(scroll_to_ && *scroll_to_ == key) && !(rename_ && *rename_ == key) && !ImGui::GetStateStorage()->GetInt(ImGui::GetID("##node"), 0)) {
        const float line = ImGui::GetTextLineHeight(), y = ImGui::GetCursorScreenPos().y;
        const auto& sight = ImGui::GetCurrentWindowRead()->ClipRect;
        if (y + line * 3.0f < sight.Min.y || y - line * 2.0f > sight.Max.y) {
            ImGui::Dummy({0.0f, line});
            ImGui::PopID();
            return;
        }
    }
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (children.empty()) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (world_.chosen(key)) flags |= ImGuiTreeNodeFlags_Selected;
    // Its kind's icon, its name.
    const std::string label = look::label(object_icon(object), World::label(object).c_str());
    // What it is, said in its line (not a tooltip): after the name, dim (its
    // kind is the icon's to say).
    std::string tail;
    const auto add_tail = [&tail](const char* text) {
        if (!tail.empty()) tail += ' ';
        tail += text;
    };
    if (!object.active) add_tail(tr("(off)"));
    if (const auto* state = object.get<scene::EditorState>()) {
        if (state->hidden) add_tail(tr("(hidden)"));
        if (state->locked) add_tail(tr("(locked)"));
    }
    if (const auto* msts = object.get<assets::MstsObject>(); msts && assets::tied_to_track(msts->kind)) add_tail(tr("(tied to the track)"));
    if (object.get<scene::Light>()) add_tail(tr("(light)"));
    if (object.get<scene::ModelLamp>()) add_tail(tr("(the model's lamp: the same at each of its placements)"));
    // A prefab's copy and its parts: in their colour.
    const bool of_prefab = object.get<scene::Prefab>() || object.get<scene::PrefabPart>();
    auto tail_tone = look::Tone::neutral;
    if (const auto note = of_prefab ? prefab_note(key, object, tail_tone) : std::string(); !note.empty()) add_tail(note.c_str());
    if (scroll_to_ && *scroll_to_ == key) {
        ImGui::SetScrollHereY(0.4f);
        scroll_to_.reset();
    }
    bool open = false;
    if (rename_ && *rename_ == key) {
        open = false;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (rename_focus_) {
            ImGui::SetKeyboardFocusHere();
            rename_focus_ = false;
        }
        if (ImGui::InputText("##rename", rename_text_, sizeof rename_text_, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) {
            world_.rename(key, rename_text_);
            rename_.reset();
        } else if (ImGui::IsItemDeactivated()) {
            rename_.reset();
        }
        if (!children.empty()) {
            ImGui::TreePush("##renamed");
            open = true;
        }
    } else {
        if (to_open) ImGui::SetNextItemOpen(true);
        // The node without its text: the text after it, ending in "..." at
        // the window's edge.
        open = ImGui::TreeNodeEx("##node", flags);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) {
            const auto& io = ImGui::GetIO();
            world_.choose(std::span(&key, 1), io.KeyCtrl ? ChooseMode::toggle : io.KeyShift ? ChooseMode::add : ChooseMode::replace);
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) focus();
        }
        if (ImGui::BeginPopupContextItem("##menu")) {
            if (!world_.chosen(key)) world_.choose(std::span(&key, 1));
            object_menu(scene_key, &object);
            ImGui::EndPopup();
        }
        // Dragged onto another: under it (the same scene).
        if (ImGui::BeginDragDropSource()) {
            ImGui::SetDragDropPayload("OPENRTS_OBJECT", &key, sizeof key);
            ImGui::TextUnformatted(label.c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget()) {
            if (const auto* payload = ImGui::AcceptDragDropPayload("OPENRTS_OBJECT")) {
                ObjectKey dragged;
                std::memcpy(&dragged, payload->Data, sizeof dragged);
                if (dragged.scene == scene_key && dragged != key) after_windows_ = [this, dragged, key] { world_.set_parent(dragged, key); };
            }
            ImGui::EndDragDropTarget();
        }
        auto colour = of_prefab ? prefab_colour : ImGui::GetStyleColorVec4(ImGuiCol_Text);
        if (!object.active) colour.w *= 0.55f;
        ImGui::PushStyleColor(ImGuiCol_Text, colour);
        look::row_text(label.c_str());
        ImGui::PopStyleColor();
        if (!tail.empty()) look::row_note(tail.c_str(), tail_tone);
    }
    if (open && !children.empty()) {
        for (auto* child : children) tree_node(scene_key, *child, filter);
        ImGui::TreePop();
    }
    ImGui::PopID();
}

void ObjectsEditor::draw_windows(const bool tree, const bool properties) {
    tree_shown_ = tree;
    if (!world_.active()) return;
    // The Hierarchy: the route's scene and the tiles' (the camera's first),
    // a tile read when opened.
    if (tree) ui::dockable_next_window();
    const std::string tree_title = std::string(tr("Hierarchy")) + "###inspector_tree";
    if (tree && ImGui::Begin(tree_title.c_str())) {
        auto& undo = world_.undo();
        const auto unsaved = world_.unsaved().size();
        const auto lamps = world_.unsaved_models().size();
        const auto tiles = (also_unsaved_ ? also_unsaved_() : 0) + (signalling_unsaved_ && signalling_unsaved_() ? 1 : 0); // the ground, the trees, the signalling's file
        const bool any = unsaved + lamps + tiles > 0;
        const std::string save_label = any && tiles     ? std::string(tr("Save (Ctrl+S)"))
                                     : unsaved && lamps ? trf("Save %zu scenes and the lamps of %zu models (Ctrl+S)", unsaved, lamps)
                                     : unsaved          ? trf("Save %zu scenes (Ctrl+S)", unsaved)
                                     : lamps            ? trf("Save the lamps of %zu models (Ctrl+S)", lamps)
                                                        : std::string(tr("Saved"));
        // Save at the left (lit while something is not saved), Undo and
        // Redo at the right; a row lower when the window is narrow. The
        // steps' names are in the Edit menu.
        const look::ButtonLook save_look{.primary = any, .quiet = !any, .enabled = any};
        const look::ButtonLook undo_look{.quiet = true, .enabled = undo.can_undo() && !world_.stepping()};
        const look::ButtonLook redo_look{.quiet = true, .enabled = undo.can_redo() && !world_.stepping()};
        const look::Icon save_icon = any ? look::Icon::save : look::Icon::check;
        static look::Flow bar; // the windows are drawn on one thread
        const auto bar_items = [&] {
            if (bar.item(look::button_width(save_icon, save_label.c_str(), save_look), 0) && look::button(save_icon, save_label.c_str(), save_look)) {
                std::string error;
                save(error);
            }
            if (bar.item(look::button_width(look::Icon::undo, tr("Undo"), undo_look), 1, true) && look::button(look::Icon::undo, tr("Undo"), undo_look))
                undo.undo();
            if (bar.item(look::button_width(look::Icon::redo, tr("Redo"), redo_look), 1, true) && look::button(look::Icon::redo, tr("Redo"), redo_look))
                undo.redo();
        };
        bar.measure(ImGui::GetContentRegionAvail().x);
        bar_items();
        bar.arrange();
        bar.draw();
        bar_items();
        bar.done();
        ImGui::SetNextItemWidth(-FLT_MIN);
        look::search_field("##objects_filter", tr("Filter the opened tiles by name"), filter_, sizeof filter_);
        std::string filter = filter_;
        std::transform(filter.begin(), filter.end(), filter.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        // Long names (a shape's, its notes) scroll sideways.
        ImGui::BeginChild("##objects_tree", {0.0f, 0.0f}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
        // (While a prefab is open, its objects alone.)
        const auto of_prefab = world_.open_prefab();
        auto scenes = of_prefab ? std::vector<SceneKey>{*of_prefab} : world_.scenes();
        // The one to scroll to may be under others.
        scroll_way_.clear();
        if (const auto* wanted = scroll_to_ ? world_.find(*scroll_to_) : nullptr)
            for (const auto* up = wanted->parent(); up; up = up->parent()) scroll_way_.push_back(up->id());
        else scroll_to_.reset();
        // The tile the camera is in, then by distance.
        const auto here = camera_tile();
        const std::int32_t cx = here.first, cz = here.second;
        std::stable_sort(scenes.begin(), scenes.end(), [&](const SceneKey& a, const SceneKey& b) {
            if (a.route != b.route) return a.route;
            if (a.track != b.track) return !a.track;
            const auto da = std::max(std::abs(a.tile_x - cx), std::abs(a.tile_z - cz));
            const auto db = std::max(std::abs(b.tile_x - cx), std::abs(b.tile_z - cz));
            return da < db;
        });
        if (!filter.empty()) {
            // Flat: the matches in the scenes read so far.
            for (const auto& key : scenes) {
                if (!world_.loaded(key)) continue;
                auto* s = world_.scene(key);
                if (!s) continue;
                for (auto* object : s->ordered()) {
                    std::string name = World::label(*object);
                    std::string lower = name;
                    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    if (lower.find(filter) == std::string::npos) continue;
                    const ObjectKey k{key, object->id()};
                    ImGui::PushID(static_cast<int>(object->id() & 0x7fffffff));
                    const std::string line = look::label(object_icon(*object), name.c_str()) + "   " + tile_label(key);
                    if (ImGui::Selectable(line.c_str(), world_.chosen(k))) {
                        const auto& io = ImGui::GetIO();
                        world_.choose(std::span(&k, 1), io.KeyCtrl ? ChooseMode::toggle : io.KeyShift ? ChooseMode::add : ChooseMode::replace);
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) focus();
                    }
                    ImGui::PopID();
                }
            }
        } else {
            for (const auto& key : scenes) {
                const std::string label = look::label(scene_icon(key), tile_label(key).c_str());
                const bool here = key.is_tile() && key.tile_x == cx && key.tile_z == cz;
                const auto error = world_.load_error(key);
                ImGui::PushID(key.prefab ? -2 - static_cast<int>(key.prefab) : key.track ? -2 : key.route ? -1 : (key.tile_x * 7919 + key.tile_z));
                // The active choice's tile open.
                if (scroll_to_ && scroll_to_->scene == key) ImGui::SetNextItemOpen(true);
                else if (key.prefab) ImGui::SetNextItemOpen(true, ImGuiCond_Once);
                const bool open = ImGui::TreeNodeEx("##scene", ImGuiTreeNodeFlags_SpanAvailWidth);
                if (ImGui::BeginDragDropTarget()) {
                    if (const auto* payload = ImGui::AcceptDragDropPayload("OPENRTS_OBJECT")) {
                        ObjectKey dragged;
                        std::memcpy(&dragged, payload->Data, sizeof dragged);
                        if (dragged.scene == key) after_windows_ = [this, dragged] { world_.set_parent(dragged, std::nullopt); };
                    }
                    ImGui::EndDragDropTarget();
                }
                if (ImGui::BeginPopupContextItem("##scene_menu")) {
                    object_menu(key, nullptr);
                    ImGui::EndPopup();
                }
                look::row_text(label.c_str());
                if (here) look::row_note(tr("(the camera is here)"));
                if (!error.empty()) look::row_note(trf("(did not read: %s)", error.c_str()).c_str(), look::Tone::bad);
                if (open) {
                    if (auto* s = world_.scene(key)) {
                        if (s->roots().empty()) ImGui::TextDisabled("%s", tr("(no objects)"));
                        // Copied: a step may change the roots.
                        const std::vector<scene::Object*> roots(s->roots().begin(), s->roots().end());
                        for (auto* root : roots) tree_node(key, *root, filter);
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    }
    if (tree) ImGui::End();

    if (properties) ui::dockable_next_window();
    const std::string inspector_title = std::string(tr("Inspector")) + "###inspector_properties";
    // No sideways scroll: its lines wrap and its fields are as wide as the
    // window (with one, a line once wider than the window stayed so).
    if (properties && ImGui::Begin(inspector_title.c_str())) inspector();
    if (properties) ImGui::End();
    if (const auto work = std::exchange(after_windows_, {})) work();
    // An edit undone at its end (a prefab put inside itself): why, at the
    // field it was made in.
    if (auto why = world_.take_refusal(); !why.empty()) {
        const auto active = world_.active_choice();
        prefab_error_ = std::move(why);
        prefab_error_at_ = active ? world_.prefab_copy(*active).value_or(*active) : ObjectKey{};
    }
    prefab_dialog();
}

// The Inspector: the components the chosen objects all have, a value they
// differ in shown "—", an edit set on each.
// A field's edit is one step while it is held (a drag, the text typed).
void ObjectsEditor::end_fields() {
    if (!world_.stepping() || world_.step_held() || ImGui::IsAnyItemActive() || (gesture_ && !gesture_->start.empty()) || ghost_) return;
    const auto step = std::exchange(edited_, {});
    world_.commit(step.empty() ? std::string(tr("Edit the fields")) : step);
}

void ObjectsEditor::inspector() {
    std::vector<ObjectKey> keys;
    std::vector<scene::Object*> objects;
    for (const auto& key : world_.choice())
        if (auto* object = world_.find(key)) {
            keys.push_back(key);
            objects.push_back(object);
        }
    if (objects.empty()) {
        look::empty_state(look::Icon::cursor, tr("Nothing is chosen"),
                          tr("Click an object in the Edit picture (a drag draws a box) or in the Hierarchy."));
        return;
    }
    // A part of a prefab's copy: what this copy has of its own is marked,
    // each with a way back.
    std::vector<scene::PrefabOverride> own;
    std::optional<scene::PrefabOverride> take_back;
    const bool part = objects.size() == 1 && objects.front()->get<scene::PrefabPart>();
    const auto copy = part ? world_.prefab_copy(keys.front()) : std::nullopt;
    if (copy) {
        own = world_.prefab_changes(*copy);
        std::erase_if(own, [&](const scene::PrefabOverride& change) { return change.object != objects.front()->get<scene::PrefabPart>()->object; });
    }
    const auto own_change = [&](const std::string_view component, const std::string_view field) -> const scene::PrefabOverride* {
        const auto it = std::find_if(own.begin(), own.end(), [&](const auto& change) { return change.component == component && change.field == field; });
        return it == own.end() ? nullptr : &*it;
    };
    // Its name, large (one object: typed over there), under it what it is.
    if (objects.size() == 1) {
        auto& object = *objects.front();
        char name[256];
        const auto given = World::own_name(object);
        std::snprintf(name, sizeof name, "%s", given.c_str());
        const auto* own_name = own_change({}, "name");
        {
            const float way_back = own_name ? take_back_width() + ImGui::GetStyle().ItemSpacing.x : 0.0f;
            const look::FontScope bold(look::Font::bold);
            ImGui::SetNextItemWidth(own_name ? -way_back : -FLT_MIN);
            if (ImGui::InputTextWithHint("##object_name", tr("Name"), name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue) && given != name)
                world_.rename(keys.front(), name);
        }
        ImGui::PushID("name");
        if (own_name && take_back_button()) take_back = *own_name;
        ImGui::PopID();
        look::hint(trf("%s  (id %llu, %s)", World::label(object).c_str(), static_cast<unsigned long long>(object.id()),
                       tile_label(keys.front().scene).c_str())
                       .c_str());
    } else {
        const look::FontScope bold(look::Font::bold);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(trf("%zu objects chosen (the last one active: %s)", objects.size(), World::label(*objects.back()).c_str()).c_str());
        ImGui::PopTextWrapPos();
    }
    // Why some may not change.
    bool any_fixed = false;
    for (const auto& key : keys) {
        const auto why = world_.why_fixed(key);
        if (why.empty()) continue;
        any_fixed = true;
        look::note(look::Icon::lock, trf("%s: %s", World::label(*world_.find(key)).c_str(), why.c_str()).c_str(), look::Tone::warn);
        if (keys.size() > 1) break;
    }
    // Whether it is active (one object).
    if (objects.size() == 1) {
        auto& object = *objects.front();
        bool active = object.active;
        if (look::checkbox(tr("Active (drawn in the game)"), &active)) {
            world_.touch(keys.front());
            object.active = active;
            world_.changed(keys.front().scene);
            world_.commit(active ? tr("Turn on") : tr("Turn off"));
        }
        if (const auto* own_active = own_change({}, "active"); own_active && take_back_button()) take_back = *own_active;
    }
    prefab_block(keys);
    // The components all of them have, in the first one's order.
    std::vector<const reflect::TypeInfo*> common;
    for (const auto& component : objects.front()->components()) {
        const auto& type = component->type();
        if (type.members.empty() && component->type_name() != "Transform") continue;
        // (A copy's prefab is told above; a part's link is the editor's.)
        if (type.name == "Prefab" || (part && type.name == "MstsLink")) continue;
        bool everywhere = true;
        for (const auto* o : objects) {
            bool has = false;
            for (const auto& c : o->components())
                if (&c->type() == &type) has = true;
            everywhere = everywhere && has;
        }
        if (everywhere) common.push_back(&type);
    }
    // What a signal is comes before where it stands.
    std::stable_partition(common.begin(), common.end(), [](const reflect::TypeInfo* type) { return type->name == "TrackSignal"; });
    const auto touch_all = [&] {
        for (const auto& key : keys) world_.touch(key);
    };
    bool edited = false;
    const reflect::TypeInfo* remove = nullptr;
    for (const auto* type : common) {
        const bool editor_state = type->name == "EditorState";
        // A card each: its header opens and closes it, the right button on it its menu.
        const bool open = look::begin_card(type->name.c_str(), component_title(type->name).c_str(), component_icon(type->name));
        if (type->name != "Transform" && !any_fixed) {
            if (ImGui::BeginPopupContextItem("##component_menu")) {
                if (ImGui::MenuItem(tr("Remove the component"))) remove = type;
                ImGui::EndPopup();
            }
        }
        if (open) {
            // (Its way back: the component goes.)
            if (const auto* put_on = own_change(type->name, {})) {
                look::note(look::Icon::prefab, tr("Put on in this copy"), look::Tone::accent);
                if (take_back_button()) take_back = *put_on;
            }
            std::vector<void*> data;
            for (auto* o : objects)
                for (const auto& c : o->components())
                    if (&c->type() == type) data.push_back(c->data());
            FieldOptions options;
            options.read_only = any_fixed && !editor_state;
            options.before_change = touch_all;
            if (!own.empty()) {
                options.changed = [&](const reflect::Member& member) { return own_change(type->name, member.name) != nullptr; };
                options.take_back = [&](const reflect::Member& member) { take_back = *own_change(type->name, member.name); };
            }
            if (type->name == "TrackAlignment" && track_ui_ && !any_fixed && keys.front().scene.track) track_ui_();
            if (type->name == "TrackSignal" && signal_ui_ && objects.size() == 1 && !any_fixed && keys.front().scene.track) signal_ui_(keys.front());
            if (type->name == "Block" && figures_.fields) {
                // (What this copy has of its own: its size and its faces together.)
                std::vector<scene::PrefabOverride> mine;
                for (const auto& change : own)
                    if (change.component == type->name && !change.field.empty()) mine.push_back(change);
                if (!mine.empty()) {
                    look::note(look::Icon::prefab, tr("This copy's own"), look::Tone::accent);
                    if (take_back_button()) after_windows_ = [this, at = *copy, mine] { world_.revert_to_prefab(at, mine); };
                }
                name_step(figures_.fields(keys, options.read_only));
            } else if (edit_members(*type, data, options)) {
                edited = true;
                edited_.clear();
            }
            if (type->name != "Transform" && !any_fixed) {
                // Small and dim at the card's right: there, not in the way.
                const look::FontScope caption(look::Font::caption);
                const look::ButtonLook how{.quiet = true};
                const float width = look::button_width(look::Icon::trash, tr("Remove the component"), how);
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (std::max)(ImGui::GetContentRegionAvail().x - width, 0.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, look::colour::text_dim);
                if (look::button(look::Icon::trash, tr("Remove the component"), how)) remove = type;
                ImGui::PopStyleColor();
            }
        }
        look::end_card();
    }
    // What the prefab's object has and this part does not.
    for (const auto& change : own) {
        if (change.component.empty() || !change.field.empty() || !change.value.is_null()) continue;
        ImGui::PushID(change.component.c_str());
        look::note(look::Icon::prefab, trf("Taken off in this copy: %s", component_title(change.component).c_str()).c_str(), look::Tone::accent);
        if (take_back_button()) take_back = change;
        ImGui::PopID();
    }
    if (edited)
        for (const auto& key : keys) world_.changed(key.scene);
    end_fields();
    if (take_back) after_windows_ = [this, at = *copy, change = *take_back] { world_.revert_to_prefab(at, std::span(&change, 1)); };
    if (remove) {
        for (std::size_t i = 0; i < objects.size(); ++i) {
            for (const auto& c : objects[i]->components()) {
                if (&c->type() != remove) continue;
                world_.touch(keys[i]);
                objects[i]->remove(*c);
                world_.changed(keys[i].scene);
                break;
            }
        }
        world_.commit(tr("Remove the component"));
    }
    if (any_fixed) return;
    // Add a component: the registry's types not on all of them.
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##add_component", look::label(look::Icon::plus, tr("Add a component...")).c_str())) {
        const auto& registry = assets::world_registry();
        for (const auto* type : registry.types()) {
            if (type->name == "Transform" || std::find(common.begin(), common.end(), type) != common.end()) continue;
            if (type->name == "Route" || type->name == "MstsWorldFile") continue; // the converter's
            if (type->name == "RouteAnchor") continue; // the map window's (beside a Route)
            if (type->name == "Prefab" || type->name == "ModelLamp" || (part && type->name == "MstsLink")) continue; // the editor's
            if (type->name == "Block") continue; // made by the Figure menu
            if (ImGui::Selectable(look::label(component_icon(type->name), component_title(type->name).c_str()).c_str())) {
                for (std::size_t i = 0; i < objects.size(); ++i) {
                    bool has = false;
                    for (const auto& c : objects[i]->components())
                        if (&c->type() == type) has = true;
                    if (has) continue;
                    world_.touch(keys[i]);
                    if (auto made = registry.make(type->name)) objects[i]->add(std::move(made));
                    // A world object's: a UiD of its tile.
                    if (type->name == "MstsObject" && keys[i].scene.is_tile() && !part) objects[i]->add<scene::MstsLink>();
                    world_.changed(keys[i].scene);
                }
                world_.commit(tr("Add a component"));
            }
        }
        ImGui::EndCombo();
    }
}

// Commands

void ObjectsEditor::copy_choice() {
    const auto text = world_.copy(world_.choice());
    if (!text.empty()) ImGui::SetClipboardText(text.c_str());
}

void ObjectsEditor::paste(const bool at_cursor) {
    const char* text = ImGui::GetClipboardText();
    if (!text || !*text) return;
    std::string error;
    std::optional<RoutePose> at;
    if (at_cursor) at = under_cursor();
    world_.paste(text, at, error);
    if (!error.empty()) std::fprintf(stderr, "%s\n", trf("paste: %s", error.c_str()).c_str());
    scroll_to_ = world_.active_choice();
}

bool ObjectsEditor::save(std::string& error) {
    if (!world_.active()) return false;
    bool ok = world_.save(error);
    if (ok && also_save_) ok = also_save_(error);
    if (ok && saved_) saved_();
    // Why not, over the picture: whichever way the save was asked for.
    if (!ok && !error.empty()) look::toast(look::Icon::error, trf("Not saved: %s", error.c_str()), look::Tone::bad, 7.0f, "save");
    return ok;
}

bool ObjectsEditor::escape() {
    if (!world_.active()) return false;
    if (gesture_ && !gesture_->start.empty() && !gizmo_cancelled_) {
        world_.cancel();
        if (!gesture_->copied.empty()) world_.choose(gesture_->copied);
        gizmo_cancelled_ = true;
        return true;
    }
    if (ghost_) {
        world_.cancel();
        ghost_.reset();
        return true;
    }
    if (press_) {
        press_.reset();
        boxing_ = false;
        return true;
    }
    if (rename_) {
        rename_.reset();
        return true;
    }
    if (const auto active = world_.active_choice()) {
        // A copy's part: back to the whole copy.
        if (const auto copy = world_.prefab_part(*active) ? world_.prefab_copy(*active) : std::nullopt) world_.choose(std::span(&*copy, 1));
        else world_.choose_none();
        return true;
    }
    if (!world_.open_prefab()) return false;
    world_.close_prefab();
    scroll_to_ = world_.active_choice();
    return true;
}

void ObjectsEditor::shortcuts(const bool picture, const std::function<bool()>& deleted) {
    const auto& io = ImGui::GetIO();
    if (io.WantTextInput) return;
    const auto global = ImGuiInputFlags_RouteGlobal;
    // With no route of the project shown too: files moved in Assets.
    if (!world_.stepping()) {
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, global)) world_.undo().undo();
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, global) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, global))
            world_.undo().redo();
    }
    if (!world_.active()) return;
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, global)) {
        std::string error;
        if (!save(error)) std::fprintf(stderr, "%s\n", error.c_str());
    }
    if (frame_.tab != Tab::edit || world_.stepping()) return;
    // The rest where the objects are: the picture or the Hierarchy.
    const auto* window = ImGui::GetCurrentContext()->NavWindow;
    const bool tree = tree_shown_ && window && std::strstr(window->Name, "###inspector_tree");
    if (!picture && !tree) return;
    std::vector<ObjectKey> choice(world_.choice().begin(), world_.choice().end());
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_D, global) && !choice.empty()) world_.duplicate(choice);
    if (ImGui::Shortcut(ImGuiKey_Delete, global) && !choice.empty() && !(picture && deleted && deleted())) world_.destroy(choice);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C, global) && !choice.empty()) copy_choice();
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_V, global)) paste(picture);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_G, global) && !choice.empty()) world_.group(choice);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_A, global)) choose_all();
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_H, global) && !choice.empty()) {
        bool all = true;
        for (const auto& key : choice) all = all && world_.hidden(key);
        world_.set_hidden(choice, !all);
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_L, global) && !choice.empty()) {
        bool all = true;
        for (const auto& key : choice) all = all && world_.locked(key);
        world_.set_locked(choice, !all);
    }
    if (ImGui::Shortcut(ImGuiKey_F2, global))
        if (const auto active = world_.active_choice()) {
            begin_rename(*active);
            scroll_to_ = active;
        }
}

bool ObjectsEditor::focus_on(const std::span<const ObjectKey> keys) {
    if (!world_.active() || !frame_.bridge || !frame_.bridge->set_camera || !frame_.frame) return false;
    const auto& camera = frame_.frame->edit_camera;
    if (!camera.valid) return false;
    // The chosen ones' sphere, by their models' boxes; one that is no model
    // itself (a group, a prefab's copy) by those under it.
    std::vector<std::pair<glm::vec3, float>> spheres;
    const auto sphere_of = [&](const ObjectKey& key) -> std::optional<std::pair<glm::vec3, float>> {
        const auto pose = world_.route_pose(key);
        const auto* object = pose && frame_.bridge->model_box ? world_.find(key) : nullptr;
        if (!object) return std::nullopt;
        std::optional<PickedObject> shown;
        if (key.scene.is_tile()) {
            if (const auto* link = object->get<scene::MstsLink>()) shown = PickedObject{link->tile_x, link->tile_z, link->uid};
        } else if (const auto ref = key.scene.prefab ? world_.game_ref(key) : std::nullopt) {
            shown = PickedObject{ref->tile_x, ref->tile_z, ref->uid};
        }
        const auto box = shown ? frame_.bridge->model_box(*shown) : std::nullopt;
        if (!box) return std::nullopt;
        const glm::vec3 size = (box->second - box->first) * pose->scale;
        return std::pair{to_scene(*pose), (std::max)(glm::length(size) * 0.5f, 1.0f)};
    };
    for (const auto& key : keys) {
        if (const auto own = sphere_of(key)) {
            spheres.push_back(*own);
            continue;
        }
        const auto had = spheres.size();
        std::vector<const scene::Object*> under;
        if (const auto* object = world_.find(key)) under.assign(object->children().begin(), object->children().end());
        while (!under.empty() && spheres.size() < 4096) {
            const auto* object = under.back();
            under.pop_back();
            if (const auto one = sphere_of({key.scene, object->id()})) spheres.push_back(*one);
            under.insert(under.end(), object->children().begin(), object->children().end());
        }
        if (spheres.size() > had) continue;
        if (const auto pose = world_.route_pose(key)) spheres.emplace_back(to_scene(*pose), 2.0f);
    }
    if (spheres.empty()) return false;
    glm::vec3 centre{0.0f};
    for (const auto& [at, r] : spheres) centre += at;
    centre /= static_cast<float>(spheres.size());
    float radius = 1.0f;
    for (const auto& [at, r] : spheres) radius = (std::max)(radius, glm::distance(at, centre) + r);
    const glm::vec3 forward = glm::normalize(glm::vec3{-glm::inverse(camera.view)[2]});
    const float distance = (std::max)(radius / std::tan(camera.fov * 0.5f) * 1.2f, 4.0f);
    const glm::vec3 eye = centre - forward * distance;
    const auto& origin = camera.origin;
    const double ex = origin.x + eye.x, ez = origin.z + eye.z;
    const auto tx = static_cast<std::int32_t>(std::floor((ex + tile_size * 0.5) / tile_size));
    const auto tz = static_cast<std::int32_t>(std::floor((ez + tile_size * 0.5) / tile_size));
    const double yaw = glm::degrees(std::atan2(forward.x, forward.z));
    const double pitch = glm::degrees(-std::asin(std::clamp(forward.y, -1.0f, 1.0f)));
    const auto place = mcp::object_value({
        {"tile_x", mcp::number_value(origin.tile_x + tx)},
        {"tile_z", mcp::number_value(origin.tile_z + tz)},
        {"x", mcp::number_value(ex - tx * tile_size)},
        {"y", mcp::number_value(origin.y + eye.y)},
        {"z", mcp::number_value(ez - tz * tile_size)},
        {"yaw", mcp::number_value(yaw)},
        {"pitch", mcp::number_value(pitch)},
    });
    return frame_.bridge->set_camera(place).empty();
}

std::vector<ObjectMark> ObjectsEditor::marks() {
    std::vector<ObjectMark> out;
    if (!world_.active()) return out;
    const auto in_game = [&](ObjectMark& mark, const ObjectKey& key) {
        const auto ref = world_.game_ref(key);
        if (!ref) return false;
        mark.tile_x = ref->tile_x;
        mark.tile_z = ref->tile_z;
        mark.uid = ref->uid;
        return true;
    };
    // A copy of a prefab: whole, then what stands in it.
    const auto add_copy = [&](const ObjectKey& key, const scene::Object& copy, const bool is_active, const bool is_open) {
        const auto pose = world_.route_pose(key);
        if (!pose) return;
        ObjectMark whole;
        whole.pose = *pose;
        whole.active = is_active;
        whole.whole = true;
        whole.open = is_open;
        out.push_back(whole);
        std::vector<const scene::Object*> stack(copy.children().begin(), copy.children().end());
        while (!stack.empty()) {
            const auto* object = stack.back();
            stack.pop_back();
            stack.insert(stack.end(), object->children().begin(), object->children().end());
            ObjectMark one;
            one.within = true;
            if (in_game(one, {key.scene, object->id()})) out.push_back(one);
        }
    };
    if (const auto open = world_.open_prefab_copy())
        if (const auto* copy = world_.find(*open)) add_copy(*open, *copy, false, true);
    constexpr std::size_t most = 32768;
    const auto active = world_.active_choice();
    for (const auto& key : world_.choice()) {
        // The chosen ones and those under them (a group's members).
        std::vector<scene::Object*> stack;
        if (auto* object = world_.find(key)) stack.push_back(object);
        while (!stack.empty()) {
            if (out.size() > most) return out;
            auto* object = stack.back();
            stack.pop_back();
            const ObjectKey k{key.scene, object->id()};
            const bool is_active = active && *active == k;
            if (object->get<scene::Prefab>()) {
                add_copy(k, *object, is_active, false);
                continue;
            }
            if (track::is_catenary_object(*object)) continue; // shown along its wires (CatenaryTools::draw_chosen)
            // Along its edges, the same (FillTools::draw_in_picture).
            if (track::is_road_object(*object) || track::is_fence_object(*object) || object->get<track::TrackPlatformBody>()) continue;
            if (const auto pose = world_.route_pose(k)) {
                ObjectMark mark;
                mark.pose = *pose;
                mark.active = is_active;
                // (BlockTools::draw_chosen, TrackOutline)
                mark.framed = object->get<scene::Block>() != nullptr || (k.scene.track && track::is_track_object(*object));
                (void)in_game(mark, k);
                out.push_back(mark);
            }
            for (auto* child : object->children()) stack.push_back(child);
        }
    }
    return out;
}

// MCP

// Each call one step of the undo, "MCP: ..." (World::set_step_prefix).
mcp::ToolResult ObjectsEditor::in_step(const std::function<mcp::ToolResult()>& work) {
    if (!world_.active()) return mcp::text_result(why_.empty() ? "the live world is off: open the project whose built route the game shows" : why_, true);
    if (world_.stepping()) return mcp::text_result("a gesture is under way in the editor: try again", true);
    world_.set_step_prefix("MCP: ");
    auto result = work();
    if (world_.stepping()) world_.commit(tr("Change an object"));
    world_.set_step_prefix({});
    if (const auto why = world_.take_refusal(); !why.empty()) return mcp::text_result("not changed: " + why, true);
    return result;
}

void ObjectsEditor::add_tools(mcp::Endpoint& endpoint) {
    using mcp::enum_schema;
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto key_schema = [](std::vector<std::pair<std::string, json5::Value>> more = {}) {
        std::vector<std::pair<std::string, json5::Value>> properties{
            {"tile_x", typed_schema("integer", "The tile scene's X (with tile_z); both left out: the route's scene.")},
            {"tile_z", typed_schema("integer", "The tile scene's Z.")},
            {"track", typed_schema("boolean", "The track scene's object (docs/editor.md stage 4).")},
            {"prefab", typed_schema("string", "A prefab's own object: the prefab's file from Content (the tool prefab).")},
            {"id", typed_schema("integer", "The object's id in its scene.")},
        };
        for (auto& p : more) properties.push_back(std::move(p));
        return properties;
    };
    const auto step = [this](const std::function<mcp::ToolResult()>& work) { return in_step(work); };
    const auto describe = [this](const ObjectKey& key) {
        auto* object = world_.find(key);
        if (!object) return mcp::null_value();
        auto state = scene::object_to_json5(*object);
        // A part of a prefab's copy: which copy's, instead of the editor's
        // own mark.
        if (object->get<scene::PrefabPart>()) {
            for (auto& [name, value] : state.members)
                if (name == "components")
                    std::erase_if(value.items, [](const json5::Value& component) {
                        const auto* type = component.find("type");
                        return type && type->is_string() && type->string == "PrefabPart";
                    });
            if (const auto copy = world_.prefab_copy(key)) mcp::set_member(state, "part_of", key_value(*copy));
        }
        mcp::set_member(state, "key", key_value(key));
        mcp::set_member(state, "label", mcp::string_value(World::label(*object)));
        if (const auto pose = world_.route_pose(key)) {
            mcp::set_member(state, "route_place", mcp::object_value({
                {"tile_x", mcp::number_value(pose->tile_x)},
                {"tile_z", mcp::number_value(pose->tile_z)},
                {"x", mcp::number_value(pose->position.x)},
                {"y", mcp::number_value(pose->position.y)},
                {"z", mcp::number_value(pose->position.z)},
            }));
        }
        const auto why = world_.why_fixed(key);
        if (!why.empty()) mcp::set_member(state, "fixed", mcp::string_value(why));
        return state;
    };

    endpoint.add_tool({
        .name = "objects_tree",
        .title = "The objects' tree",
        .description = "The live world's scenes and objects (docs/editor.md 3.1). Without tile_x/tile_z: the scenes (the route's, the "
                       "track scene, the tiles' with a scene file), each with its key. With them (or route: true, track: true, prefab: "
                       "a prefab's file): that scene's objects in the hierarchy's order, a page at a time (offset, limit up to 500): id, "
                       "name, label, parent, children, components.",
        .input_schema = object_schema({{"tile_x", typed_schema("integer", "A tile scene's X.")},
                                       {"tile_z", typed_schema("integer", "A tile scene's Z.")},
                                       {"route", typed_schema("boolean", "The route's scene.")},
                                       {"track", typed_schema("boolean", "The track scene (docs/editor.md stage 4).")},
                                       {"prefab", typed_schema("string", "A prefab's scene, by its file (the tool prefab).")},
                                       {"offset", typed_schema("integer", "The first object (0 default).")},
                                       {"limit", typed_schema("integer", "How many (1..500, default 100).")}}),
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!world_.active()) return reply(mcp::text_result(why_.empty() ? "the live world is off" : why_, true));
                const auto* x = args.find("tile_x");
                const auto* z = args.find("tile_z");
                const auto* route = args.find("route");
                const auto* track = args.find("track");
                const bool track_scene = track && track->is_boolean() && track->boolean;
                const auto* prefab = args.find("prefab");
                const bool prefab_scene = prefab && prefab->is_string() && scene::prefab_file(prefab->string);
                if (!(x && z) && !(route && route->is_boolean() && route->boolean) && !track_scene && !prefab_scene) {
                    std::vector<json5::Value> list;
                    for (const auto& key : world_.scenes()) {
                        std::vector<std::pair<std::string, json5::Value>> m;
                        if (key.track) m.emplace_back("track", mcp::boolean_value(true));
                        else if (key.route) m.emplace_back("route", mcp::boolean_value(true));
                        else {
                            m.emplace_back("tile_x", mcp::number_value(key.tile_x));
                            m.emplace_back("tile_z", mcp::number_value(key.tile_z));
                        }
                        m.emplace_back("loaded", mcp::boolean_value(world_.loaded(key)));
                        list.push_back(mcp::object_value(std::move(m)));
                    }
                    return reply(mcp::text_result(json5::write(mcp::array_value(std::move(list)), {.strict = true})));
                }
                SceneKey key{.route = true};
                if (prefab_scene) key = world_.prefab_scene(prefab->string);
                else if (track_scene) key = SceneKey::track_scene();
                else if (x && z && x->is_number() && z->is_number()) key = SceneKey::tile(static_cast<std::int32_t>(x->number), static_cast<std::int32_t>(z->number));
                auto* s = world_.scene(key);
                if (!s) return reply(mcp::text_result("the scene did not read: " + world_.load_error(key), true));
                const auto all = s->ordered();
                const auto offset = static_cast<std::size_t>(std::clamp(number_of(args.find("offset"), 0.0), 0.0, 1e9));
                const auto limit = static_cast<std::size_t>(std::clamp(number_of(args.find("limit"), 100.0), 1.0, 500.0));
                std::vector<json5::Value> list;
                for (std::size_t i = offset; i < all.size() && list.size() < limit; ++i) {
                    const auto* o = all[i];
                    std::vector<json5::Value> components;
                    for (const auto& c : o->components()) components.push_back(mcp::string_value(std::string(c->type_name())));
                    list.push_back(mcp::object_value({
                        {"id", mcp::number_value(static_cast<double>(o->id()))},
                        {"name", mcp::string_value(o->name)},
                        {"label", mcp::string_value(World::label(*o))},
                        {"parent", o->parent() ? mcp::number_value(static_cast<double>(o->parent()->id())) : mcp::null_value()},
                        {"children", mcp::number_value(static_cast<double>(o->children().size()))},
                        {"components", mcp::array_value(std::move(components))},
                    }));
                }
                reply(mcp::text_result(json5::write(mcp::object_value({{"total", mcp::number_value(static_cast<double>(all.size()))},
                                                                       {"offset", mcp::number_value(static_cast<double>(offset))},
                                                                       {"objects", mcp::array_value(std::move(list))}}),
                                                    {.strict = true})));
            },
    });
    endpoint.add_tool({
        .name = "object_read",
        .title = "Read an object",
        .description = "An object of the live world: its components with their fields (as the scene files have them), its place on "
                       "the route, and why it may not change (fixed) if so.",
        .input_schema = object_schema(key_schema(), {"id"}),
        .call =
            [this, describe](const json5::Value& args, const mcp::Reply& reply) {
                const auto key = key_of(args);
                if (!key || !world_.find(*key)) return reply(mcp::text_result("no such object", true));
                reply(mcp::text_result(json5::write(describe(*key), {.strict = true})));
            },
    });
    endpoint.add_tool({
        .name = "object_create",
        .title = "Place a model or a prefab",
        .description = "A new world object with a model (a static object) at a route place: tile_x, tile_z, x, z metres in the tile, "
                       "y the height (left out: the ground's there), yaw degrees (0 north, 90 east). model: the file as the scenes name "
                       "it (a shape of the route's SHAPES or GLOBAL/SHAPES, e.g. \"house.s\"). prefab: a copy of that prefab instead. "
                       "Without either: an empty object. One step of the undo; the new object is chosen.",
        .input_schema = object_schema({{"model", typed_schema("string", "The model's file.")},
                                       {"prefab", typed_schema("string", "A prefab's file from Content (\"Prefabs/lamp.prefab.json5\").")},
                                       {"name", typed_schema("string", "Its name.")},
                                       {"tile_x", typed_schema("integer", "The tile's X.")},
                                       {"tile_z", typed_schema("integer", "The tile's Z.")},
                                       {"x", typed_schema("number", "Metres east in the tile.")},
                                       {"y", typed_schema("number", "Height, metres (left out: the ground's).")},
                                       {"z", typed_schema("number", "Metres north in the tile.")},
                                       {"yaw", typed_schema("number", "Degrees, 0 north, 90 east.")}},
                                      {"tile_x", "tile_z", "x", "z"}),
        .changes = true,
        .call =
            [this, step, describe](const json5::Value& args, const mcp::Reply& reply) {
                reply(step([&] {
                    for (const char* needed : {"tile_x", "tile_z", "x", "z"})
                        if (const auto* value = args.find(needed); !value || !value->is_number())
                            return mcp::text_result(std::string("not made: ") + needed + " is needed (a number)", true);
                    RoutePose at;
                    at.tile_x = static_cast<std::int32_t>(number_of(args.find("tile_x"), 0));
                    at.tile_z = static_cast<std::int32_t>(number_of(args.find("tile_z"), 0));
                    at.position = {number_of(args.find("x"), 0), number_of(args.find("y"), 0), number_of(args.find("z"), 0)};
                    if (!args.find("y") && frame_.bridge && frame_.bridge->ground_at)
                        if (const auto hit = frame_.bridge->ground_at(route_of(at))) at.position.y = hit->place.y;
                    at.rotation = glm::angleAxis(glm::radians(static_cast<float>(number_of(args.find("yaw"), 0))), glm::vec3{0.0f, 1.0f, 0.0f});
                    at = normalised(at);
                    const auto* model = args.find("model");
                    const auto* name = args.find("name");
                    const std::string label = name && name->is_string() ? name->string : std::string();
                    const auto* prefab = args.find("prefab");
                    std::optional<ObjectKey> made;
                    if (prefab && prefab->is_string() && !prefab->string.empty()) {
                        std::string error;
                        made = world_.create_prefab_copy(prefab->string, at, label, error);
                        if (!made) return mcp::text_result("not made: " + error, true);
                    } else if (model && model->is_string() && !model->string.empty()) {
                        std::string error;
                        const auto slash = model->string.find_last_of("/\\");
                        made = world_.create_model(model->string, at, label.empty() ? model->string.substr(slash == std::string::npos ? 0 : slash + 1) : label,
                                                   error);
                        if (!made) return mcp::text_result("not made: " + error, true);
                    } else {
                        made = world_.create_empty(at, label.empty() ? std::string("Object") : label);
                        if (!made) return mcp::text_result("not made", true);
                    }
                    return mcp::text_result(json5::write(describe(*made), {.strict = true}));
                }));
            },
    });
    endpoint.add_tool({
        .name = "object_set",
        .title = "Set an object's fields",
        .description = "Sets fields of a component of an object (its members by name, as object_read shows them; a vector as an "
                       "array, a turn as [x, y, z, w]; a list whole, its items as object_read shows them), or its name, or its "
                       "place: route_place {tile_x, tile_z, x, y, z} and yaw "
                       "(degrees). add_component / remove_component by type name (object_read lists them; Light, Model ...). One step "
                       "of the undo. Fixed objects (locked, tied to the track) refuse all but the EditorState component.",
        .input_schema = object_schema(key_schema({{"component", typed_schema("string", "The component's type name.")},
                                                  {"fields", typed_schema("object", "Member name to value.")},
                                                  {"name", typed_schema("string", "A new name.")},
                                                  {"route_place", typed_schema("object", "{tile_x, tile_z, x, y, z}: where it goes.")},
                                                  {"yaw", typed_schema("number", "Its heading, degrees (with route_place or alone).")},
                                                  {"add_component", typed_schema("string", "A component type to add.")},
                                                  {"remove_component", typed_schema("string", "A component type to remove.")}}),
                                      {"id"}),
        .changes = true,
        .call =
            [this, step, describe](const json5::Value& args, const mcp::Reply& reply) {
                reply(step([&] {
                    const auto key = key_of(args);
                    auto* object = key ? world_.find(*key) : nullptr;
                    if (!object) return mcp::text_result("no such object", true);
                    const auto why = world_.why_fixed(*key);
                    const auto* component_name = args.find("component");
                    const bool editor_state = component_name && component_name->is_string() && component_name->string == "EditorState";
                    if (!why.empty() && !editor_state) return mcp::text_result("fixed: " + why, true);
                    world_.touch(*key);
                    std::string notes;
                    if (const auto* name = args.find("name"); name && name->is_string()) object->name = name->string;
                    if (const auto* add = args.find("add_component"); add && add->is_string()) {
                        auto made = assets::world_registry().make(add->string);
                        if (!made) return mcp::text_result("unknown component " + add->string, true);
                        object->add(std::move(made));
                    }
                    if (const auto* gone = args.find("remove_component"); gone && gone->is_string()) {
                        if (auto* c = object->find(gone->string)) object->remove(*c);
                    }
                    if (component_name && component_name->is_string()) {
                        auto* c = object->find(component_name->string);
                        if (!c) return mcp::text_result("it has no " + component_name->string, true);
                        if (const auto* fields = args.find("fields"); fields && fields->is_object()) {
                            for (const auto& [member_name, value] : fields->members) {
                                const auto* member = c->type().find(member_name);
                                if (!member) {
                                    notes += "no member " + member_name + "; ";
                                    continue;
                                }
                                if (member->type.kind == reflect::Kind::list || member->type.kind == reflect::Kind::structure) {
                                    // As the scene's file has it.
                                    if (member->read_only) {
                                        notes += member_name + " not set (read only); ";
                                        continue;
                                    }
                                    reflect::Reading reading{.live = true};
                                    reflect::from_json5(c->type(), c->data(), mcp::object_value({{member->name, value}}), reading);
                                    for (const auto& issue : reading.issues) notes += issue + "; ";
                                    continue;
                                }
                                reflect::Value v;
                                if (value.is_boolean()) v = value.boolean;
                                else if (value.is_number()) {
                                    if (member->type.kind == reflect::Kind::integer || member->type.kind == reflect::Kind::object)
                                        v = static_cast<std::int64_t>(value.number);
                                    else v = value.number;
                                } else if (value.is_string()) v = value.string;
                                else if (value.is_array()) {
                                    reflect::Vector vector{};
                                    for (std::size_t i = 0; i < (std::min)(value.items.size(), std::size_t{4}); ++i)
                                        vector[i] = value.items[i].is_number() ? value.items[i].number : 0.0;
                                    v = vector;
                                }
                                if (!member->set(c->data(), v)) notes += member_name + " not set (its type); ";
                            }
                        }
                    }
                    world_.changed(key->scene);
                    if (const auto* place = args.find("route_place"); place && place->is_object()) {
                        if (auto pose = world_.route_pose(*key)) {
                            pose->tile_x = static_cast<std::int32_t>(number_of(place->find("tile_x"), pose->tile_x));
                            pose->tile_z = static_cast<std::int32_t>(number_of(place->find("tile_z"), pose->tile_z));
                            pose->position = {number_of(place->find("x"), pose->position.x), number_of(place->find("y"), pose->position.y),
                                              number_of(place->find("z"), pose->position.z)};
                            world_.set_route_pose(*key, normalised(*pose));
                        }
                    }
                    if (const auto* yaw = args.find("yaw"); yaw && yaw->is_number()) {
                        if (auto pose = world_.route_pose(*key)) {
                            pose->rotation = glm::angleAxis(glm::radians(static_cast<float>(yaw->number)), glm::vec3{0.0f, 1.0f, 0.0f});
                            world_.set_route_pose(*key, *pose);
                        }
                    }
                    world_.commit(tr("Change an object"));
                    ObjectKey now = *key;
                    if (const auto it = world_.moved().find(now); it != world_.moved().end()) now = it->second;
                    return mcp::text_result((notes.empty() ? std::string() : notes + "\n") + json5::write(describe(now), {.strict = true}));
                }));
            },
    });
    endpoint.add_tool({
        .name = "objects_edit",
        .title = "Delete, duplicate, group, parent",
        .description = "action: delete, duplicate or group the objects (keys: [{tile_x, tile_z, id}], one scene for group), or parent: "
                       "the first key under `parent` ({tile_x, tile_z, id}; null: a root). hide/show and lock/unlock in the editor. One "
                       "step of the undo; the result's objects are chosen.",
        .input_schema = object_schema({{"action", enum_schema({"delete", "duplicate", "group", "parent", "hide", "show", "lock", "unlock"}, "What to do.")},
                                       {"keys", typed_schema("array", "The objects: [{tile_x, tile_z, id}].")},
                                       {"parent", typed_schema("object", "parent: the new parent's key (null: a root).")}},
                                      {"action", "keys"}),
        .changes = true,
        .call =
            [this, step](const json5::Value& args, const mcp::Reply& reply) {
                reply(step([&] {
                    std::vector<ObjectKey> keys;
                    if (const auto* list = args.find("keys"); list && list->is_array())
                        for (const auto& item : list->items)
                            if (const auto key = key_of(item); key && world_.find(*key)) keys.push_back(*key);
                    if (keys.empty()) return mcp::text_result("no such objects", true);
                    for (const auto& key : keys)
                        if (world_.prefab_open_at(key)) return mcp::text_result("fixed: " + world_.why_fixed(key), true);
                    const auto* action = args.find("action");
                    const std::string what = action && action->is_string() ? action->string : std::string();
                    std::vector<ObjectKey> result;
                    if (what == "delete") world_.destroy(keys);
                    else if (what == "duplicate") result = world_.duplicate(keys);
                    else if (what == "group") {
                        if (const auto made = world_.group(keys)) result.push_back(*made);
                    } else if (what == "parent") {
                        std::optional<ObjectKey> parent;
                        if (const auto* p = args.find("parent"); p && p->is_object()) parent = key_of(*p);
                        if (!world_.set_parent(keys.front(), parent)) return mcp::text_result("refused (another scene, its own subtree, or fixed)", true);
                    } else if (what == "hide" || what == "show") world_.set_hidden(keys, what == "hide");
                    else if (what == "lock" || what == "unlock") world_.set_locked(keys, what == "lock");
                    else return mcp::text_result("unknown action", true);
                    std::vector<json5::Value> made;
                    for (const auto& key : result) made.push_back(key_value(key));
                    return mcp::text_result(json5::write(mcp::object_value({{"done", mcp::string_value(what)}, {"objects", mcp::array_value(std::move(made))}}),
                                                         {.strict = true}));
                }));
            },
    });
    endpoint.add_tool({
        .name = "objects_choose",
        .title = "Choose objects",
        .description = "The editor's choice: keys [{tile_x, tile_z, id}] chosen (mode replace, add or toggle), or none: nothing chosen. "
                       "Returns what is chosen.",
        .input_schema = object_schema({{"keys", typed_schema("array", "The objects.")},
                                       {"mode", enum_schema({"replace", "add", "toggle"}, "How (replace default).")}}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!world_.active()) return reply(mcp::text_result("the live world is off", true));
                std::vector<ObjectKey> keys;
                if (const auto* list = args.find("keys"); list && list->is_array())
                    for (const auto& item : list->items)
                        if (const auto key = key_of(item); key && world_.find(*key)) keys.push_back(*key);
                const auto* mode = args.find("mode");
                const auto how = mode && mode->is_string() ? (mode->string == "add" ? ChooseMode::add : mode->string == "toggle" ? ChooseMode::toggle : ChooseMode::replace)
                                                           : ChooseMode::replace;
                if (keys.empty() && how == ChooseMode::replace) world_.choose_none();
                else world_.choose(keys, how);
                // The tree shows it, as after a click in the picture.
                scroll_to_ = world_.active_choice();
                std::vector<json5::Value> chosen;
                for (const auto& key : world_.choice()) chosen.push_back(key_value(key));
                reply(mcp::text_result(json5::write(mcp::array_value(std::move(chosen)), {.strict = true})));
            },
    });
    endpoint.add_tool({
        .name = "objects_history",
        .title = "Undo, redo, save",
        .description = "undo or redo the editor's last step (any, the person's too), or save: the changed scenes written into the "
                       "project (then it builds). Returns the steps to undo and redo next.",
        .input_schema = object_schema({{"action", enum_schema({"undo", "redo", "save"}, "What to do.")}}, {"action"}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                const auto* action = args.find("action");
                const std::string what = action && action->is_string() ? action->string : std::string();
                // Files moved are taken back with the live world off too.
                if (!world_.active() && what != "undo" && what != "redo") return reply(mcp::text_result("the live world is off", true));
                if (world_.stepping()) return reply(mcp::text_result("a gesture is under way in the editor: try again", true));
                auto& undo = world_.undo();
                if (what == "undo") {
                    if (!undo.can_undo()) return reply(mcp::text_result("nothing to undo", true));
                    if (!undo.undo()) return reply(mcp::text_result("the step could not be undone, nothing was changed: the Assets window's lines say why", true));
                } else if (what == "redo") {
                    if (!undo.can_redo()) return reply(mcp::text_result("nothing to redo", true));
                    if (!undo.redo()) return reply(mcp::text_result("the step could not be done again, nothing was changed: the Assets window's lines say why", true));
                } else if (what == "save") {
                    std::string error;
                    if (!save(error)) return reply(mcp::text_result("not saved: " + error, true));
                } else {
                    return reply(mcp::text_result("unknown action", true));
                }
                reply(mcp::text_result(json5::write(mcp::object_value({{"done", mcp::string_value(what)},
                                                                       {"undo_next", mcp::string_value(undo.undo_name())},
                                                                       {"redo_next", mcp::string_value(undo.redo_name())},
                                                                       {"unsaved_scenes", mcp::number_value(static_cast<double>(world_.unsaved().size()))},
                                                                       {"unsaved_models", mcp::number_value(static_cast<double>(world_.unsaved_models().size()))},
                                                                       {"unsaved_tiles", mcp::number_value(static_cast<double>(also_unsaved_ ? also_unsaved_() : 0))},
                                                                       {"unsaved_signalling", mcp::boolean_value(signalling_unsaved_ && signalling_unsaved_())}}),
                                                    {.strict = true})));
            },
    });
    add_prefab_tool(endpoint, step);
}

} // namespace openrts::editor
