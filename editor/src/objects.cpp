#include "objects.hpp"

#include "field_ui.hpp"

#include <openrts/assets/content_resolver.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/ui/game_view.hpp>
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

namespace openrts::editor {

using ui::tr;
using ui::trf;
namespace json5 = core::json5;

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

// The component types' names as the Inspector shows them.
std::string component_title(const std::string_view name) {
    static const std::pair<std::string_view, const char*> titles[] = {
        {"Transform", "Place, turn and scale"},
        {"Model", "Model"},
        {"Light", "Light"},
        {"MstsLink", "Its place in the MSTS original"},
        {"EditorState", "In the editor"},
        {"MstsObject", "MSTS world object"},
        {"MstsSignal", "MSTS signal"},
        {"MstsTransfer", "MSTS transfer (a decal)"},
        {"Forest", "Forest"},
        {"MstsLevelCrossing", "MSTS level crossing"},
        {"MstsCarSpawner", "MSTS car spawner"},
        {"MstsSpeedPost", "MSTS speed post"},
        {"MstsPickup", "MSTS pickup"},
        {"MstsDyntrack", "MSTS dynamic track"},
        {"Route", "Route"},
        {"MstsWorldFile", "The .w file's other blocks"},
    };
    for (const auto& [key, title] : titles)
        if (key == name) return tr(title);
    return std::string(name);
}

bool model_file(const std::string& path) {
    std::string lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower.ends_with(".s") || lower.ends_with(".gltf") || lower.ends_with(".glb");
}

std::string tile_label(const SceneKey& key) {
    if (key.track) return tr("The track scene");
    if (key.route) return tr("The route's scene");
    return trf("Tile %d, %d", key.tile_x, key.tile_z);
}

// The objects' keys as MCP gives and takes them.
json5::Value key_value(const ObjectKey& key) {
    std::vector<std::pair<std::string, json5::Value>> members;
    if (key.scene.track) members.emplace_back("track", mcp::boolean_value(true));
    else if (!key.scene.route) {
        members.emplace_back("tile_x", mcp::number_value(key.scene.tile_x));
        members.emplace_back("tile_z", mcp::number_value(key.scene.tile_z));
    }
    members.emplace_back("id", mcp::number_value(static_cast<double>(key.id)));
    return mcp::object_value(std::move(members));
}

std::optional<ObjectKey> key_of(const json5::Value& args) {
    const auto* id = args.find("id");
    if (!id || !id->is_number()) return std::nullopt;
    const auto* x = args.find("tile_x");
    const auto* z = args.find("tile_z");
    SceneKey scene{.route = true};
    if (const auto* track = args.find("track"); track && track->is_boolean() && track->boolean) scene = SceneKey::track_scene();
    else if (x && z && x->is_number() && z->is_number()) scene = SceneKey::tile(static_cast<std::int32_t>(x->number), static_cast<std::int32_t>(z->number));
    return ObjectKey{scene, static_cast<scene::ObjectId>(id->number)};
}

double number_of(const json5::Value* value, const double fallback) {
    return value && value->is_number() ? value->number : fallback;
}

} // namespace

// The gizmo's drag: the objects moved, each one's matrix at its start.
struct ObjectsEditor::Gesture {
    std::vector<std::pair<ObjectKey, glm::mat4>> start;
    glm::mat4 pivot{1.0f};
    ImGuizmo::OPERATION operation = ImGuizmo::TRANSLATE;
};

ObjectsEditor::ObjectsEditor() = default;
ObjectsEditor::~ObjectsEditor() {
    if (texture_worker_.joinable()) texture_worker_.join();
}

void ObjectsEditor::update(const ObjectsFrame& frame) {
    frame_ = frame;
    has_mouse_ = false;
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
                const auto* holder = scene::derived(*object) ? object->parent() : object;
                if (const auto* model = holder ? holder->get<scene::Model>() : nullptr) world_.reread_lamps(model->file.path);
            }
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
    if (const auto tiles = also_unsaved_ ? also_unsaved_() : 0; tiles > 0) text += "  " + trf("(%zu ground tiles unsaved, Ctrl+S)", tiles);
    return text;
}

// Scene space (the viewer's: metres from the Edit camera's origin)

glm::vec3 ObjectsEditor::to_scene(const RoutePose& pose) const {
    const auto& origin = frame_.frame->edit_camera.origin;
    return {static_cast<float>((pose.tile_x - origin.tile_x) * tile_size + pose.position.x - origin.x),
            static_cast<float>(pose.position.y - origin.y),
            static_cast<float>((pose.tile_z - origin.tile_z) * tile_size + pose.position.z - origin.z)};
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
        if (key.scene.route || !world_.why_fixed(key).empty()) continue;
        auto* object = world_.find(key);
        if (!object) continue;
        bool under = false;
        for (const scene::Object* up = object->parent(); up; up = up->parent())
            if (world_.chosen({key.scene, up->id()})) under = true;
        if (!under) out.push_back(key);
    }
    return out;
}

// The Edit picture

void ObjectsEditor::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered) {
    if (!world_.active() || frame_.tab != Tab::edit || !frame_.frame || !frame_.frame->edit_camera.valid) return;
    const auto& io = ImGui::GetIO();
    // A model dragged from the Assets window: its object follows the ground
    // under the cursor, made with the first frame over the picture.
    if (ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload("OPENRTS_ASSET", ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
            const std::string file(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
            if (model_file(file)) {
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
                        ghost_ = world_.create_model(file, *at, slash == std::string::npos ? file : file.substr(slash + 1), error, false);
                        ghost_file_ = file;
                    } else if (ghost_) {
                        world_.set_route_pose(*ghost_, *at);
                    }
                }
                if (payload->IsDelivery() && ghost_) {
                    // Into the tile it stands in (commit), chosen.
                    world_.commit(tr("Place a model"));
                    auto made = *ghost_;
                    if (const auto it = world_.moved().find(made); it != world_.moved().end()) made = it->second;
                    world_.choose(std::span(&made, 1));
                    ghost_.reset();
                }
            }
        }
        ImGui::EndDragDropTarget();
    }

    ImGuizmo::BeginFrame();
    const bool gizmo_tool = frame_.tool == Tool::move || frame_.tool == Tool::rotate || frame_.tool == Tool::scale;
    if (gizmo_tool) draw_gizmo(pos, size);
    const bool gizmo_mouse = gizmo_tool && (ImGuizmo::IsOver() || ImGuizmo::IsUsing() || (gesture_ && !gesture_->start.empty()));
    has_mouse_ = has_mouse_ || gizmo_mouse || boxing_;

    // A click chooses what it meets, a drag a box (the GPU's ids); Alt
    // turns the view round, the right button flies it.
    // (The Ground tool's clicks are its brushes'.)
    // (The Track tool's are its pieces' and points'.)
    // (The Track objects tool's place and drag signals.)
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt && !gizmo_mouse && !ghost_ && frame_.tool != Tool::terrain
        && frame_.tool != Tool::track && frame_.tool != Tool::track_objects)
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
                frame_.bridge->pick(x0, y0, x1, y1, [this, mode, box, serial](const PickResult& result) {
                    if (serial != pick_serial_) return; // a later one asked
                    choose_picked(result, mode, box);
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
    for (const auto& picked : result.objects) {
        const auto key = world_.by_uid(picked.tile_x, picked.tile_z, picked.uid);
        if (!key || world_.locked(*key)) continue; // a locked one is not chosen in the picture
        keys.push_back(*key);
        if (!box) break;
    }
    if (keys.empty()) {
        if (mode == ChooseMode::replace) world_.choose_none();
        return;
    }
    world_.choose(keys, mode);
    scroll_to_ = world_.active_choice();
}

void ObjectsEditor::draw_gizmo(const ImVec2 pos, const ImVec2 size) {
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
        const auto lead_matrix = scene_matrix(lead);
        if (!lead_matrix) return;
        // Without its scale: the gizmo's handles keep their size.
        for (int k = 0; k < 3; ++k) pivot[k] = glm::vec4{glm::normalize(glm::vec3{(*lead_matrix)[k]}), 0.0f};
        pivot[3] = (*lead_matrix)[3];
        if (snap.pivot == PivotMode::centre && keys.size() > 1) {
            glm::vec3 centre{0.0f};
            for (const auto& key : keys)
                if (const auto m = scene_matrix(key)) centre += glm::vec3{(*m)[3]};
            pivot[3] = glm::vec4{centre / static_cast<float>(keys.size()), 1.0f};
        }
        if (snap.space == Space::world && operation != ImGuizmo::SCALE) {
            const glm::vec4 at = pivot[3];
            pivot = glm::mat4{1.0f};
            pivot[3] = at;
        }
        gesture_ = std::make_unique<Gesture>();
        gesture_->pivot = pivot;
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
    glm::mat4 place = gesture_->pivot;
    glm::mat4 delta{1.0f};
    const bool was_using = !gesture_->start.empty();
    ImGuizmo::PushID(0x0b1ec7);
    ImGuizmo::Manipulate(&view[0][0], &projection[0][0], operation, snap.space == Space::world ? ImGuizmo::WORLD : ImGuizmo::LOCAL,
                         &place[0][0], &delta[0][0], snapping ? steps : nullptr);
    const bool using_now = ImGuizmo::IsUsing();
    ImGuizmo::PopID();
    if (!using_now) {
        if (was_using && !gizmo_cancelled_) {
            world_.commit(operation == ImGuizmo::TRANSLATE ? tr("Move") : operation == ImGuizmo::SCALE ? tr("Scale") : tr("Turn"));
            scroll_to_ = world_.active_choice();
        }
        gizmo_cancelled_ = false;
        gesture_.reset();
        return;
    }
    if (gizmo_cancelled_) return;
    if (!was_using) {
        // The drag begins: Shift copies first, the copies move.
        if (io.KeyShift) world_.duplicate(movable());
        for (const auto& key : movable()) {
            const auto m = scene_matrix(key);
            if (!m) continue;
            world_.touch_tree(key);
            gesture_->start.emplace_back(key, *m);
        }
        if (gesture_->start.empty()) {
            gizmo_cancelled_ = true;
            return;
        }
    }
    // The whole change since the start, applied to each from its start.
    const glm::mat4 change = place * glm::inverse(gesture_->pivot);
    for (const auto& [key, start] : gesture_->start) {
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
    if (object) {
        const ObjectKey key{scene_key, object->id()};
        if (ImGui::MenuItem(tr("Rename"), "F2")) begin_rename(key);
        if (ImGui::MenuItem(tr("To it (F)"), "F")) focus();
    }
    if (ImGui::MenuItem(tr("Duplicate"), "Ctrl+D", false, any)) world_.duplicate(world_.choice());
    if (ImGui::MenuItem(tr("Delete"), "Delete", false, any)) world_.destroy(std::vector<ObjectKey>(choice.begin(), choice.end()));
    if (ImGui::MenuItem(tr("Copy"), "Ctrl+C", false, any)) copy_choice();
    if (ImGui::MenuItem(tr("Paste"), "Ctrl+V")) paste(false);
    if (ImGui::MenuItem(tr("Group"), "Ctrl+G", false, any)) world_.group(std::vector<ObjectKey>(choice.begin(), choice.end()), tr("Group"));
    ImGui::Separator();
    bool all_hidden = any, all_locked = any;
    for (const auto& key : choice) {
        all_hidden = all_hidden && world_.hidden(key);
        all_locked = all_locked && world_.locked(key);
    }
    if (ImGui::MenuItem(all_hidden ? tr("Show in the editor") : tr("Hide in the editor"), "Ctrl+H", false, any))
        world_.set_hidden(std::vector<ObjectKey>(choice.begin(), choice.end()), !all_hidden);
    if (ImGui::MenuItem(all_locked ? tr("Unlock") : tr("Lock"), "Ctrl+L", false, any))
        world_.set_locked(std::vector<ObjectKey>(choice.begin(), choice.end()), !all_locked);
    ImGui::Separator();
    if (ImGui::MenuItem(tr("Choose the same models"), nullptr, false, any)) world_.choose_same_model();
    if (ImGui::MenuItem(tr("Choose all in these scenes"), "Ctrl+A", false, any)) world_.choose_all();
    // A new one: under the object, else where the view's centre meets the
    // ground (in that tile).
    const auto new_place = [&] {
        if (const auto centre = view_centre()) return *centre;
        return RoutePose{.tile_x = scene_key.tile_x, .tile_z = scene_key.tile_z};
    };
    if (ImGui::MenuItem(tr("Make an empty object"))) {
        std::optional<ObjectKey> parent;
        if (object) parent = ObjectKey{scene_key, object->id()};
        world_.create_empty(new_place(), tr("Object"), parent);
    }
    if (ImGui::MenuItem(tr("Make a light"))) {
        std::optional<ObjectKey> parent;
        if (object) parent = ObjectKey{scene_key, object->id()};
        if (const auto made = world_.create_empty(new_place(), tr("Light"), parent)) {
            if (auto* o = world_.find(*made)) {
                world_.touch(*made);
                o->add<scene::Light>();
                if (parent) o->transform().position = {0.0, 2.0, 0.0};
                world_.changed(made->scene);
                world_.commit(tr("Make a light"));
            }
        }
    }
}

void ObjectsEditor::tree_node(const SceneKey& scene_key, scene::Object& object, const std::string& filter) {
    const ObjectKey key{scene_key, object.id()};
    const auto children = object.children();
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (children.empty()) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (world_.chosen(key)) flags |= ImGuiTreeNodeFlags_Selected;
    std::string label = World::label(object);
    // What it is, said in its line (not a tooltip).
    if (const auto* state = object.get<scene::EditorState>()) {
        if (state->hidden) label += "  " + std::string(tr("(hidden)"));
        if (state->locked) label += "  " + std::string(tr("(locked)"));
    }
    if (const auto* msts = object.get<assets::MstsObject>(); msts && assets::tied_to_track(msts->kind))
        label += "  " + trf("(%s, tied to the track)", formats::to_string(msts->kind));
    if (object.get<scene::Light>()) label += "  " + std::string(tr("(light)"));
    if (object.get<scene::ModelLamp>()) label += "  " + std::string(tr("(the model's lamp: the same at each of its placements)"));
    ImGui::PushID(static_cast<int>(object.id() & 0x7fffffff));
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
        open = ImGui::TreeNodeEx("##node", flags, "%s", label.c_str());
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
                if (dragged.scene == scene_key && dragged != key) world_.set_parent(dragged, key);
            }
            ImGui::EndDragDropTarget();
        }
    }
    if (open && !children.empty()) {
        for (auto* child : children) tree_node(scene_key, *child, filter);
        ImGui::TreePop();
    }
    ImGui::PopID();
}

void ObjectsEditor::draw_windows() {
    if (!world_.active()) return;
    // The Hierarchy: the route's scene and the tiles' (the camera's first),
    // a tile read when opened.
    ui::dockable_next_window();
    const std::string tree_title = std::string(tr("Hierarchy")) + "###inspector_tree";
    if (ImGui::Begin(tree_title.c_str())) {
        auto& undo = world_.undo();
        const auto unsaved = world_.unsaved().size();
        const auto lamps = world_.unsaved_models().size();
        ImGui::BeginDisabled(unsaved + lamps == 0);
        const std::string save_label = unsaved && lamps ? trf("Save %zu scenes and the lamps of %zu models (Ctrl+S)", unsaved, lamps)
                                     : unsaved          ? trf("Save %zu scenes (Ctrl+S)", unsaved)
                                     : lamps            ? trf("Save the lamps of %zu models (Ctrl+S)", lamps)
                                                        : std::string(tr("Saved"));
        if (ImGui::SmallButton(save_label.c_str())) {
            std::string error;
            save(error);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!undo.can_undo() || world_.stepping());
        if (ImGui::SmallButton(undo.can_undo() ? trf("Undo: %s", undo.undo_name().c_str()).c_str() : tr("Undo"))) undo.undo();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!undo.can_redo() || world_.stepping());
        if (ImGui::SmallButton(undo.can_redo() ? trf("Redo: %s", undo.redo_name().c_str()).c_str() : tr("Redo"))) undo.redo();
        ImGui::EndDisabled();
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##objects_filter", tr("Filter the opened tiles by name"), filter_, sizeof filter_);
        std::string filter = filter_;
        std::transform(filter.begin(), filter.end(), filter.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        ImGui::Separator();
        // Long names (a shape's, its notes) scroll sideways.
        ImGui::BeginChild("##objects_tree", {0.0f, 0.0f}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
        const auto& camera = frame_.frame->edit_camera;
        auto scenes = world_.scenes();
        // The tile the camera is in, then by distance.
        std::int32_t cx = camera.origin.tile_x, cz = camera.origin.tile_z;
        {
            const double ex = camera.origin.x + camera.eye.x, ez = camera.origin.z + camera.eye.z;
            cx += static_cast<std::int32_t>(std::floor((ex + tile_size * 0.5) / tile_size));
            cz += static_cast<std::int32_t>(std::floor((ez + tile_size * 0.5) / tile_size));
        }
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
                    const std::string line = name + "   " + tile_label(key);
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
                std::string label = tile_label(key);
                if (!key.route && key.tile_x == cx && key.tile_z == cz) label += "  " + std::string(tr("(the camera is here)"));
                const auto error = world_.load_error(key);
                if (!error.empty()) label += "  " + trf("(did not read: %s)", error.c_str());
                ImGui::PushID(key.track ? -2 : key.route ? -1 : (key.tile_x * 7919 + key.tile_z));
                // The active choice's tile open.
                if (scroll_to_ && scroll_to_->scene == key) ImGui::SetNextItemOpen(true);
                const bool open = ImGui::TreeNodeEx("##scene", ImGuiTreeNodeFlags_SpanAvailWidth, "%s", label.c_str());
                if (ImGui::BeginDragDropTarget()) {
                    if (const auto* payload = ImGui::AcceptDragDropPayload("OPENRTS_OBJECT")) {
                        ObjectKey dragged;
                        std::memcpy(&dragged, payload->Data, sizeof dragged);
                        if (dragged.scene == key) world_.set_parent(dragged, std::nullopt);
                    }
                    ImGui::EndDragDropTarget();
                }
                if (ImGui::BeginPopupContextItem("##scene_menu")) {
                    object_menu(key, nullptr);
                    ImGui::EndPopup();
                }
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
    ImGui::End();

    ui::dockable_next_window();
    const std::string inspector_title = std::string(tr("Inspector")) + "###inspector_properties";
    if (ImGui::Begin(inspector_title.c_str(), nullptr, ImGuiWindowFlags_HorizontalScrollbar)) inspector();
    ImGui::End();
}

// The Inspector: the components the chosen objects all have, a value they
// differ in shown "—", an edit set on each.
void ObjectsEditor::inspector() {
    std::vector<ObjectKey> keys;
    std::vector<scene::Object*> objects;
    for (const auto& key : world_.choice())
        if (auto* object = world_.find(key)) {
            keys.push_back(key);
            objects.push_back(object);
        }
    if (objects.empty()) {
        ImGui::TextWrapped("%s", tr("Nothing is chosen: click an object in the Edit picture (a drag draws a box), or in the Hierarchy."));
        return;
    }
    ImGui::PushTextWrapPos(0.0f);
    if (objects.size() == 1) {
        auto& object = *objects.front();
        ImGui::TextUnformatted(trf("%s  (id %llu, %s)", World::label(object).c_str(), static_cast<unsigned long long>(object.id()),
                                   tile_label(keys.front().scene).c_str())
                                   .c_str());
    } else {
        ImGui::TextUnformatted(trf("%zu objects chosen (the last one active: %s)", objects.size(), World::label(*objects.back()).c_str()).c_str());
    }
    // Why some may not change.
    bool any_fixed = false;
    for (const auto& key : keys) {
        const auto why = world_.why_fixed(key);
        if (why.empty()) continue;
        any_fixed = true;
        ImGui::TextColored({1.0f, 0.75f, 0.35f, 1.0f}, "%s", trf("%s: %s", World::label(*world_.find(key)).c_str(), why.c_str()).c_str());
        if (keys.size() > 1) break;
    }
    ImGui::PopTextWrapPos();
    // Its name and whether it is active (one object).
    if (objects.size() == 1) {
        auto& object = *objects.front();
        char name[256];
        std::snprintf(name, sizeof name, "%s", object.name.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputTextWithHint("##object_name", tr("Name"), name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue) && object.name != name)
            world_.rename(keys.front(), name);
        bool active = object.active;
        if (ImGui::Checkbox(tr("Active (drawn in the game)"), &active)) {
            world_.touch(keys.front());
            object.active = active;
            world_.changed(keys.front().scene);
            world_.commit(active ? tr("Turn on") : tr("Turn off"));
        }
    }
    ImGui::Separator();
    // The components all of them have, in the first one's order.
    std::vector<const reflect::TypeInfo*> common;
    for (const auto& component : objects.front()->components()) {
        const auto& type = component->type();
        if (type.members.empty() && component->type_name() != "Transform") continue;
        bool everywhere = true;
        for (const auto* o : objects) {
            bool has = false;
            for (const auto& c : o->components())
                if (&c->type() == &type) has = true;
            everywhere = everywhere && has;
        }
        if (everywhere) common.push_back(&type);
    }
    const auto touch_all = [&] {
        for (const auto& key : keys) world_.touch(key);
    };
    bool edited = false;
    const reflect::TypeInfo* remove = nullptr;
    for (const auto* type : common) {
        ImGui::PushID(type->name.c_str());
        const bool editor_state = type->name == "EditorState";
        const bool open = ImGui::CollapsingHeader(component_title(type->name).c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        if (type->name != "Transform" && !any_fixed) {
            if (ImGui::BeginPopupContextItem("##component_menu")) {
                if (ImGui::MenuItem(tr("Remove the component"))) remove = type;
                ImGui::EndPopup();
            }
        }
        if (open) {
            std::vector<void*> data;
            for (auto* o : objects)
                for (const auto& c : o->components())
                    if (&c->type() == type) data.push_back(c->data());
            FieldOptions options;
            options.read_only = any_fixed && !editor_state;
            options.before_change = touch_all;
            if (edit_members(*type, data, options)) edited = true;
            if (type->name != "Transform" && !any_fixed) {
                if (ImGui::SmallButton(tr("Remove the component"))) remove = type;
            }
        }
        ImGui::PopID();
    }
    if (edited)
        for (const auto& key : keys) world_.changed(key.scene);
    // A field's edit is one step while it is held (a drag, the text typed).
    if (world_.stepping() && !ImGui::IsAnyItemActive() && (!gesture_ || gesture_->start.empty()) && !ghost_) world_.commit(tr("Edit the fields"));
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
    ImGui::Separator();
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##add_component", tr("Add a component..."))) {
        const auto& registry = assets::world_registry();
        for (const auto* type : registry.types()) {
            if (type->name == "Transform" || std::find(common.begin(), common.end(), type) != common.end()) continue;
            if (type->name == "Route" || type->name == "MstsWorldFile") continue; // the converter's
            if (ImGui::Selectable(component_title(type->name).c_str())) {
                for (std::size_t i = 0; i < objects.size(); ++i) {
                    bool has = false;
                    for (const auto& c : objects[i]->components())
                        if (&c->type() == type) has = true;
                    if (has) continue;
                    world_.touch(keys[i]);
                    if (auto made = registry.make(type->name)) objects[i]->add(std::move(made));
                    // A world object's: a UiD of its tile.
                    if (type->name == "MstsObject" && !keys[i].scene.route) objects[i]->add<scene::MstsLink>();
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
    return ok;
}

bool ObjectsEditor::escape() {
    if (!world_.active()) return false;
    if (gesture_ && !gesture_->start.empty() && !gizmo_cancelled_) {
        world_.cancel();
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
    if (world_.choice().empty()) return false;
    world_.choose_none();
    return true;
}

void ObjectsEditor::shortcuts(const bool picture) {
    if (!world_.active()) return;
    const auto& io = ImGui::GetIO();
    if (io.WantTextInput) return;
    const auto global = ImGuiInputFlags_RouteGlobal;
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, global)) {
        std::string error;
        if (!save(error)) std::fprintf(stderr, "%s\n", error.c_str());
    }
    if (!world_.stepping()) {
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, global)) world_.undo().undo();
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, global) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, global))
            world_.undo().redo();
    }
    if (frame_.tab != Tab::edit || world_.stepping()) return;
    // The rest where the objects are: the picture or the Hierarchy.
    const auto* window = ImGui::GetCurrentContext()->NavWindow;
    const bool tree = window && std::strstr(window->Name, "###inspector_tree");
    if (!picture && !tree) return;
    std::vector<ObjectKey> choice(world_.choice().begin(), world_.choice().end());
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_D, global) && !choice.empty()) world_.duplicate(choice);
    if (ImGui::Shortcut(ImGuiKey_Delete, global) && !choice.empty()) world_.destroy(choice);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C, global) && !choice.empty()) copy_choice();
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_V, global)) paste(picture);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_G, global) && !choice.empty()) world_.group(choice, tr("Group"));
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_A, global) && !choice.empty()) world_.choose_all();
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

bool ObjectsEditor::focus() {
    if (!world_.active() || !frame_.bridge || !frame_.bridge->set_camera || !frame_.frame) return false;
    const auto& camera = frame_.frame->edit_camera;
    if (!camera.valid) return false;
    // The chosen ones' sphere, by their models' boxes.
    std::vector<std::pair<glm::vec3, float>> spheres;
    for (const auto& key : world_.choice()) {
        const auto pose = world_.route_pose(key);
        if (!pose) continue;
        const glm::vec3 at = to_scene(*pose);
        float radius = 2.0f;
        auto* object = world_.find(key);
        const auto* link = object ? object->get<scene::MstsLink>() : nullptr;
        if (link && frame_.bridge->model_box)
            if (const auto box = frame_.bridge->model_box({link->tile_x, link->tile_z, link->uid})) {
                const glm::vec3 size = (box->second - box->first) * pose->scale;
                radius = (std::max)(glm::length(size) * 0.5f, 1.0f);
            }
        spheres.emplace_back(at, radius);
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
    const auto active = world_.active_choice();
    for (const auto& key : world_.choice()) {
        // The chosen ones and those under them (a group's members).
        std::vector<scene::Object*> stack;
        if (auto* object = world_.find(key)) stack.push_back(object);
        while (!stack.empty()) {
            auto* object = stack.back();
            stack.pop_back();
            const ObjectKey k{key.scene, object->id()};
            const auto pose = world_.route_pose(k);
            if (pose) {
                ObjectMark mark;
                mark.pose = *pose;
                mark.active = active && *active == key && object == world_.find(key);
                if (const auto ref = world_.game_ref(k)) {
                    mark.tile_x = ref->tile_x;
                    mark.tile_z = ref->tile_z;
                    mark.uid = ref->uid;
                }
                out.push_back(mark);
            }
            for (auto* child : object->children()) stack.push_back(child);
            if (out.size() > 4096) return out;
        }
    }
    return out;
}

// MCP

void ObjectsEditor::add_tools(mcp::Endpoint& endpoint) {
    using mcp::enum_schema;
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto key_schema = [](std::vector<std::pair<std::string, json5::Value>> more = {}) {
        std::vector<std::pair<std::string, json5::Value>> properties{
            {"tile_x", typed_schema("integer", "The tile scene's X (with tile_z); both left out: the route's scene.")},
            {"tile_z", typed_schema("integer", "The tile scene's Z.")},
            {"track", typed_schema("boolean", "The track scene's object (docs/editor.md stage 4).")},
            {"id", typed_schema("integer", "The object's id in its scene.")},
        };
        for (auto& p : more) properties.push_back(std::move(p));
        return properties;
    };
    // Each call one step of the undo, "MCP: ..." (World::set_step_prefix).
    const auto step = [this](const std::function<mcp::ToolResult()>& work) {
        if (!world_.active()) return mcp::text_result(why_.empty() ? "the live world is off: open the project whose built route the game shows" : why_, true);
        if (world_.stepping()) return mcp::text_result("a gesture is under way in the editor: try again", true);
        world_.set_step_prefix("MCP: ");
        auto result = work();
        if (world_.stepping()) world_.commit("edit");
        world_.set_step_prefix({});
        return result;
    };
    const auto describe = [this](const ObjectKey& key) {
        auto* object = world_.find(key);
        if (!object) return mcp::null_value();
        auto state = scene::object_to_json5(*object);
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
                       "track scene, the tiles' with a scene file), each with its key. With them (or route: true, track: true): that "
                       "scene's objects in the hierarchy's order, a page at a time (offset, limit up to 500): id, name, label, parent, "
                       "children, components.",
        .input_schema = object_schema({{"tile_x", typed_schema("integer", "A tile scene's X.")},
                                       {"tile_z", typed_schema("integer", "A tile scene's Z.")},
                                       {"route", typed_schema("boolean", "The route's scene.")},
                                       {"track", typed_schema("boolean", "The track scene (docs/editor.md stage 4).")},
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
                if (!(x && z) && !(route && route->is_boolean() && route->boolean) && !track_scene) {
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
                if (track_scene) key = SceneKey::track_scene();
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
        .name = "asset_used_by",
        .title = "Where a file is used",
        .description = "Where a model or a texture is used in the open project's live world (docs/editor.md 2.3), every scene read "
                       "for it. file: a file name or path (a .s, .gltf, .glb; an .ace, .dds, .png, .jpg, .tga, .bmp), matched by "
                       "its name. A model: the objects whose Model places it (their keys for object_read). A texture: the "
                       "placed MSTS models (.s) whose images name it, each with how many objects place it (read in the "
                       "background, a few seconds on a big route).",
        .input_schema = object_schema({{"file", typed_schema("string", "The file's name or path.")},
                                       {"limit", typed_schema("integer", "How many objects or models at most (1..1000, default 200).")}},
                                      {"file"}),
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!world_.active()) return reply(mcp::text_result(why_.empty() ? "the live world is off" : why_, true));
                const auto* file = args.find("file");
                if (!file || !file->is_string() || file->string.empty()) return reply(mcp::text_result("file: a file name or path", true));
                const auto base = [](const std::string& path) {
                    const auto cut = path.find_last_of("/\\");
                    return core::fold_case(cut == std::string::npos ? path : path.substr(cut + 1));
                };
                const auto name = base(file->string);
                const auto dot = name.rfind('.');
                const auto extension = dot == std::string::npos ? std::string{} : name.substr(dot);
                const bool model = extension == ".s" || extension == ".gltf" || extension == ".glb";
                const bool texture = extension == ".ace" || extension == ".dds" || extension == ".png" || extension == ".jpg"
                                  || extension == ".jpeg" || extension == ".tga" || extension == ".bmp";
                if (!model && !texture) return reply(mcp::text_result("not a model's or a texture's file: " + file->string, true));
                const auto limit = static_cast<std::size_t>(std::clamp(number_of(args.find("limit"), 200.0), 1.0, 1000.0));
                std::vector<json5::Value> objects;
                std::map<std::string, std::size_t> placed; // a texture's: each model's path, how many place it
                std::size_t matched = 0, unread = 0;
                for (const auto& key : world_.scenes()) {
                    auto* s = world_.scene(key);
                    if (!s) {
                        ++unread;
                        continue;
                    }
                    for (const auto* o : s->ordered()) {
                        const auto* m = o->get<scene::Model>();
                        if (!m || m->file.path.empty()) continue;
                        if (texture) {
                            ++placed[m->file.path];
                            continue;
                        }
                        if (base(m->file.path) != name) continue;
                        ++matched;
                        if (objects.size() >= limit) continue;
                        objects.push_back(mcp::object_value({{"key", key_value(World::key_of(key, *o))},
                                                             {"label", mcp::string_value(World::label(*o))},
                                                             {"model", mcp::string_value(m->file.path)}}));
                    }
                }
                if (model) {
                    return reply(mcp::text_result(json5::write(mcp::object_value({{"objects_matched", mcp::number_value(static_cast<double>(matched))},
                                                                                   {"scenes_unread", mcp::number_value(static_cast<double>(unread))},
                                                                                   {"objects", mcp::array_value(std::move(objects))}}),
                                                               {.strict = true})));
                }
                // A texture: the models' images, read off the main thread.
                const auto vfs = frame_.bridge && frame_.bridge->vfs ? frame_.bridge->vfs() : nullptr;
                const auto* content = world_.content();
                if (!vfs || !content) return reply(mcp::text_result("the game has no files yet", true));
                if (texture_search_.load()) return reply(mcp::text_result("a texture's search runs already", true));
                texture_search_ = true;
                if (texture_worker_.joinable()) texture_worker_.join();
                std::string route(content->route().filename());
                texture_worker_ = std::thread([this, vfs, route, placed = std::move(placed), name, base, limit, unread, reply] {
                    const assets::ContentResolver resolver(vfs);
                    const assets::AssetContext context{.route_name = route};
                    std::vector<json5::Value> models;
                    std::size_t matched_models = 0, unread_models = 0, checked = 0;
                    for (const auto& [path, count] : placed) {
                        if (!core::fold_case(path).ends_with(".s")) continue;
                        ++checked;
                        const auto resolved = resolver.resolve(assets::AssetKind::shape, path, context);
                        if (!resolved.found()) {
                            ++unread_models;
                            continue;
                        }
                        const auto loaded = assets::load_msts_shape(*vfs, *resolved.resolved_path);
                        if (!loaded.model.error.empty()) {
                            ++unread_models;
                            continue;
                        }
                        const bool uses = std::any_of(loaded.model.images.begin(), loaded.model.images.end(),
                                                      [&](const std::string& image) { return base(image) == name; });
                        if (!uses) continue;
                        ++matched_models;
                        if (models.size() < limit)
                            models.push_back(mcp::object_value({{"model", mcp::string_value(path)},
                                                                {"path", mcp::string_value(resolved.resolved_path->str())},
                                                                {"objects", mcp::number_value(static_cast<double>(count))}}));
                    }
                    texture_search_ = false;
                    reply(mcp::text_result(json5::write(mcp::object_value({{"models_matched", mcp::number_value(static_cast<double>(matched_models))},
                                                                           {"models_checked", mcp::number_value(static_cast<double>(checked))},
                                                                           {"models_unread", mcp::number_value(static_cast<double>(unread_models))},
                                                                           {"scenes_unread", mcp::number_value(static_cast<double>(unread))},
                                                                           {"models", mcp::array_value(std::move(models))}}),
                                                        {.strict = true})));
                });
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
        .title = "Place a model",
        .description = "A new world object with a model (a static object) at a route place: tile_x, tile_z, x, z metres in the tile, "
                       "y the height (left out: the ground's there), yaw degrees (0 north, 90 east). model: the file as the scenes name "
                       "it (a shape of the route's SHAPES or GLOBAL/SHAPES, e.g. \"house.s\"). Without model: an empty object. One step "
                       "of the undo; the new object is chosen.",
        .input_schema = object_schema({{"model", typed_schema("string", "The model's file.")},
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
                    std::optional<ObjectKey> made;
                    if (model && model->is_string() && !model->string.empty()) {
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
                       "array, a turn as [x, y, z, w]), or its name, or its place: route_place {tile_x, tile_z, x, y, z} and yaw "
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
                    world_.commit("set");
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
                    const auto* action = args.find("action");
                    const std::string what = action && action->is_string() ? action->string : std::string();
                    std::vector<ObjectKey> result;
                    if (what == "delete") world_.destroy(keys);
                    else if (what == "duplicate") result = world_.duplicate(keys);
                    else if (what == "group") {
                        if (const auto made = world_.group(keys, "Group")) result.push_back(*made);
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
                if (!world_.active()) return reply(mcp::text_result("the live world is off", true));
                if (world_.stepping()) return reply(mcp::text_result("a gesture is under way in the editor: try again", true));
                const auto* action = args.find("action");
                const std::string what = action && action->is_string() ? action->string : std::string();
                auto& undo = world_.undo();
                if (what == "undo") {
                    if (!undo.undo()) return reply(mcp::text_result("nothing to undo", true));
                } else if (what == "redo") {
                    if (!undo.redo()) return reply(mcp::text_result("nothing to redo", true));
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
                                                                       {"unsaved_tiles", mcp::number_value(static_cast<double>(also_unsaved_ ? also_unsaved_() : 0))}}),
                                                    {.strict = true})));
            },
    });
}

} // namespace openrts::editor
