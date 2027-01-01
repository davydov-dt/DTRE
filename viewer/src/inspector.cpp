// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "inspector.hpp"

#include <set>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>

#include <openrts/renderer/model_assets.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/model_renderer.hpp>

#include "hud_style.hpp"
#include "mod_files.hpp"
#include "train_view.hpp"
#include "ui_slider.hpp"
#include "ui_text.hpp"
#include "viewer_state.hpp"

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#endif

namespace openrts::viewer {
namespace {

namespace fs = std::filesystem;

constexpr const char* default_mod = default_edits_mod;

[[nodiscard]] std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

[[nodiscard]] std::string trim(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return std::string(text);
}

[[nodiscard]] std::string file_name(const core::VirtualPath& path) { return std::string(path.filename()); }

[[nodiscard]] std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

[[nodiscard]] fs::path from_utf8(std::string_view text) { return fs::path(std::u8string(text.begin(), text.end())); }

[[nodiscard]] const char* kind_name(const formats::WorldObjectKind kind) {
    using K = formats::WorldObjectKind;
    switch (kind) {
    case K::static_object: return tr("object");
    case K::track: return tr("track");
    case K::gantry: return tr("catenary mast");
    case K::collide_object: return tr("obstacle");
    case K::signal: return tr("signal");
    case K::speed_post: return tr("speed post");
    case K::transfer: return tr("ground texture");
    case K::forest: return tr("forest");
    case K::level_crossing: return tr("level crossing");
    case K::pickup: return tr("pickup");
    case K::car_spawner: return tr("road traffic");
    }
    return "?";
}

// MSTS's light materials (formats::ShapeVertexState).
[[nodiscard]] std::string light_name(const std::int32_t material) {
    switch (material) {
    case -1: return tr("vertex colour");
    case -5: return tr("normal");
    case -6: return tr("shiny 25");
    case -7: return tr("shiny 750");
    case -8: return "FullBright";
    case -9: return tr("circumference");
    case -11: return tr("half bright");
    case -12: return tr("dark shade");
    default: return std::to_string(material);
    }
}

[[nodiscard]] const char* role_name(const TrainView::Role role) {
    switch (role) {
    case TrainView::Role::driven: return tr("driven");
    case TrainView::Role::ai: return tr("traffic (AI)");
    case TrainView::Role::standing: return tr("standing");
    }
    return "?";
}

// Where the ray from `eye` along `direction` enters the box `bounds` of a
// shape placed by `transform` (the ray's parameter); `inside`: the eye is
// in it (then where it leaves); `enter`: where it enters, 0 inside.
struct Hit {
    float t{};
    bool inside = false;
    float enter{};
};
[[nodiscard]] std::optional<Hit> ray_box(const glm::vec3& eye, const glm::vec3& direction, const glm::mat4& transform,
                                         const renderer::ModelBounds& bounds) {
    if (bounds.radius <= 0.0f) return std::nullopt;
    const glm::mat4 inverse = glm::inverse(transform);
    const glm::vec3 origin{inverse * glm::vec4{eye, 1.0f}};
    const glm::vec3 way{inverse * glm::vec4{direction, 0.0f}};
    float near_t = 0.0f, far_t = std::numeric_limits<float>::max();
    bool inside = true;
    for (int axis = 0; axis < 3; ++axis) {
        const float lo = bounds.min[axis], hi = bounds.max[axis];
        if (origin[axis] < lo || origin[axis] > hi) inside = false;
        if (std::abs(way[axis]) < 1e-9f) {
            if (origin[axis] < lo || origin[axis] > hi) return std::nullopt;
            continue;
        }
        float a = (lo - origin[axis]) / way[axis];
        float b = (hi - origin[axis]) / way[axis];
        if (a > b) std::swap(a, b);
        near_t = (std::max)(near_t, a);
        far_t = (std::min)(far_t, b);
        if (near_t > far_t) return std::nullopt;
    }
    if (far_t < 0.0f) return std::nullopt;
    return Hit{.t = inside ? far_t : near_t, .inside = inside, .enter = near_t};
}

} // namespace

Inspector::Inspector() {
    const auto mod = remembered("inspector_mod").value_or(default_mod);
    std::snprintf(mod_, sizeof mod_, "%s", mod.c_str());
}

void Inspector::select(const Selection& selection) noexcept {
    selection_ = selection;
    scroll_to_selection_ = true;
}

std::optional<Inspector::Resolved> Inspector::resolve(const InspectorWorld& world) const {
    if (selection_.kind == Selection::Kind::world && world.instances) {
        for (const auto& instance : *world.instances) {
            if (instance.uid != selection_.uid || instance.world_tile_x != selection_.tile_x || instance.world_tile_z != selection_.tile_z)
                continue;
            return Resolved{.shape = instance.source_path, .transform = instance.transform, .name = file_name(instance.source_path), .instance = &instance};
        }
    }
    if (selection_.kind == Selection::Kind::car && world.trains) {
        const auto cars = world.trains->inspected_cars(selection_.train);
        if (selection_.car < cars.size()) {
            const auto& car = cars[selection_.car];
            return Resolved{.shape = car.shape, .transform = car.transform.value_or(glm::mat4{1.0f}), .name = car.name};
        }
    }
    return std::nullopt;
}

std::optional<std::pair<float, Inspector::Selection>> Inspector::nearest(const glm::vec3& eye, const glm::vec3& direction, const InspectorWorld& world) const {
    if (!world.library) return std::nullopt;
    // By the meshes, not the boxes (2026-12-08: a catenary's box, one big
    // cube round its wires, took the clicks meant for what is behind): the
    // boxes the ray goes through, nearest first, each model's triangles
    // tested until a box begins past the nearest triangle met.
    struct Candidate {
        float enter{};
        const renderer::RenderModel* model = nullptr;
        glm::mat4 transform{1.0f};
        Selection selection;
    };
    std::vector<Candidate> candidates;
    const auto consider = [&](const renderer::RenderModel* model, const glm::mat4& transform, const Selection& selection) {
        // Nothing drawn near to choose by; a model made before the
        // inspector was first opened (its meshes on their way,
        // ModelRenderer::editor_resources) by its box meanwhile.
        if (!model || (!model->has_pick_mesh() && model->made_for_editor())) return;
        if (const auto hit = ray_box(eye, direction, transform, model->bounds()))
            candidates.push_back({.enter = hit->enter, .model = model, .transform = transform, .selection = selection});
    };
    if (world.instances) {
        for (const auto& instance : *world.instances) {
            if (instance.source_path.empty()) continue;
            consider(world.library->find(instance.source_path), instance.transform,
                     {.kind = Selection::Kind::world, .tile_x = instance.world_tile_x, .tile_z = instance.world_tile_z, .uid = instance.uid});
        }
    }
    if (world.trains) {
        for (const auto& train : world.trains->summaries()) {
            const auto cars = world.trains->inspected_cars(train.id);
            for (const auto& car : cars) {
                if (!car.transform || car.shape.empty()) continue;
                consider(world.library->find(car.shape), *car.transform, {.kind = Selection::Kind::car, .train = train.id, .car = car.index});
            }
        }
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.enter < b.enter; });
    std::optional<std::pair<float, Selection>> best;
    for (const auto& candidate : candidates) {
        if (best && candidate.enter > best->first) break;
        // The ray in the shape's space: the same steps (an affine map).
        const glm::mat4 inverse = glm::inverse(candidate.transform);
        const glm::vec3 origin{inverse * glm::vec4{eye, 1.0f}};
        const glm::vec3 way{inverse * glm::vec4{direction, 0.0f}};
        const auto t = candidate.model->made_for_editor() ? candidate.model->ray_hit(origin, way) : std::optional<float>{candidate.enter};
        if (t && (!best || *t < best->first)) best = std::pair{*t, candidate.selection};
    }
    return best;
}

void Inspector::pick(const glm::vec3& eye, const glm::vec3& direction, const InspectorWorld& world) {
    if (const auto met = nearest(eye, direction, world)) select(met->second);
}

std::optional<std::pair<std::size_t, float>> Inspector::pick_car(const glm::vec3& eye, const glm::vec3& direction, const InspectorWorld& world,
                                                                 const std::uint64_t train, const bool through) const {
    if (!world.library || !world.trains) return std::nullopt;
    if (!through) {
        const auto met = nearest(eye, direction, world);
        if (!met || met->second.kind != Selection::Kind::car || met->second.train != train) return std::nullopt;
        return std::pair{met->second.car, met->first};
    }
    // Its cars alone, by their boxes: the nearest one's.
    std::optional<std::pair<std::size_t, float>> best;
    for (const auto& car : world.trains->inspected_cars(train)) {
        const auto* model = car.transform && !car.shape.empty() ? world.library->find(car.shape) : nullptr;
        if (!model) continue;
        const auto hit = ray_box(eye, direction, *car.transform, model->bounds());
        if (hit && (!best || hit->enter < best->second)) best = std::pair{car.index, hit->enter};
    }
    return best;
}

void Inspector::add_selection_lines(const InspectorWorld& world, std::vector<renderer::WideLine>& lines) const {
    if (!open_ || !world.library) return;
    const auto chosen = resolve(world);
    if (!chosen) return;
    auto* model = world.library->find(chosen->shape);
    if (!model) return;
    const auto bounds = model->bounds();
    if (bounds.radius <= 0.0f) return;
    glm::vec3 corners[8];
    for (int k = 0; k < 8; ++k) {
        const glm::vec3 local{(k & 1) ? bounds.max.x : bounds.min.x, (k & 2) ? bounds.max.y : bounds.min.y,
                              (k & 4) ? bounds.max.z : bounds.min.z};
        corners[k] = glm::vec3{chosen->transform * glm::vec4{local, 1.0f}};
    }
    static constexpr int edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& edge : edges) lines.push_back({corners[edge[0]], corners[edge[1]], 0xff20e0ffu, 2.5f});
    add_lamp_lines(world, chosen->shape, chosen->transform, lines);
}

std::string Inspector::report(const InspectorWorld& world) const {
    std::string text = open_ ? "open" : "shut";
    const auto chosen = resolve(world);
    if (!chosen) return text + ", nothing chosen";
    text += ", " + std::string(selection_.kind == Selection::Kind::car ? "car " : "object ") + chosen->name + " (" + chosen->shape.str() + ")";
    if (chosen->instance) text += std::string(", ") + formats::to_string(chosen->instance->kind) + " UiD " + std::to_string(chosen->instance->uid);
    if (const auto* model = world.library ? world.library->find(chosen->shape) : nullptr) {
        std::size_t fullbright = 0;
        for (const auto& primitive : model->primitives())
            if (primitive.light_material == -8) ++fullbright;
        text += ", " + std::to_string(model->primitives().size()) + " primitive states (" + std::to_string(fullbright) + " FullBright)";
        // openRTS's materials (PBR stage 4): the parts with layers over RTS's.
        for (const auto& p : model->primitives()) {
            if (p.material_layers.empty()) continue;
            const auto& m = p.material;
            char line[256];
            std::snprintf(line, sizeof line, "; part %u %s: roughness %.2f metallic %.2f specular %.2f%s%s%s from", p.index, p.image.c_str(), m.roughness,
                          m.metallic, m.specular, m.packed_maps() ? " ORM" : "", m.normal ? " normal" : "", m.emissive ? " emissive" : "");
            text += line;
            for (const auto& [layer, patch] : p.material_layers) text += std::string(" ") + formats::layer_name(layer);
        }
        for (const auto& message : model->material_messages()) text += "; " + message;
    }
    return text;
}

void Inspector::fly_to(const InspectorWorld& world) {
    const auto chosen = resolve(world);
    if (!chosen || !world.library) return;
    const auto* model = world.library->find(chosen->shape);
    const auto bounds = model ? model->bounds() : renderer::ModelBounds{};
    const glm::vec3 centre{chosen->transform * glm::vec4{bounds.center, 1.0f}};
    const float scale = glm::length(glm::vec3{chosen->transform[0]});
    const float reach = (std::max)(bounds.radius * scale, 2.0f) * 1.6f + 4.0f;
    fly_to_ = std::pair{centre + glm::normalize(glm::vec3{1.0f, 0.55f, 1.0f}) * reach, centre};
}

namespace {

// What was left of a shape, no longer left.
template <typename File>
[[nodiscard]] std::optional<File> take_left(std::vector<std::pair<core::VirtualPath, File>>& left, const core::VirtualPath& shape) {
    const auto it = std::find_if(left.begin(), left.end(), [&](const auto& one) { return one.first.key() == shape.key(); });
    if (it == left.end()) return std::nullopt;
    std::optional<File> file(std::move(it->second));
    left.erase(it);
    return file;
}

} // namespace

std::string Inspector::unsaved_model() const {
    if (material_dirty_ && material_path_) return material_path_->str();
    if (look_dirty_ && edited_path_) return edited_path_->str();
    if (!materials_left_.empty()) return materials_left_.front().first.str();
    return looks_left_.empty() ? std::string() : looks_left_.front().first.str();
}

std::string Inspector::save_models(const InspectorWorld& world) {
    // The shapes left first, each made the one being edited.
    while (!materials_left_.empty() || (material_dirty_ && material_path_)) {
        const auto shape = material_dirty_ && material_path_ ? *material_path_ : materials_left_.front().first;
        (void)material_file(world, shape);
        save_material(world, shape);
        if (material_dirty_) return material_status_;
    }
    while (!looks_left_.empty() || (look_dirty_ && edited_path_)) {
        const auto shape = look_dirty_ && edited_path_ ? *edited_path_ : looks_left_.front().first;
        (void)edited(world, shape);
        save_edit(world, shape);
        if (look_dirty_) return status_;
    }
    return {};
}

std::vector<editor::ModelEdit> Inspector::edits(const InspectorWorld& world) const {
    std::vector<editor::ModelEdit> out;
    std::string mod = trim(mod_);
    if (mod.empty()) mod = default_mod;
    const auto add = [&](const core::VirtualPath& shape, const bool material, std::string bytes) {
        const auto file = material ? renderer::shape_material_path(shape) : renderer::shape_override_path(shape);
        out.push_back({.shape = shape.str(), .material = material, .file = world.root / "MODS_OPENRTS" / from_utf8(mod) / from_utf8(file.str()), .bytes = std::move(bytes)});
    };
    const auto material = [&](const core::VirtualPath& shape, const formats::ShapeMaterialFile& data) {
        add(shape, true, data.empty() ? std::string() : formats::write_shape_material(data));
    };
    const auto look = [&](const core::VirtualPath& shape, const formats::ShapeOverride& data) {
        add(shape, false, data.empty() ? std::string() : formats::write_shape_override(data));
    };
    if (material_dirty_ && material_path_) material(*material_path_, material_);
    if (look_dirty_ && edited_path_) look(*edited_path_, edited_);
    for (const auto& [shape, data] : materials_left_) material(shape, data);
    for (const auto& [shape, data] : looks_left_) look(shape, data);
    return out;
}

bool Inspector::put_back(const InspectorWorld& world, const editor::ModelEdit& edit) {
    const auto shape = core::VirtualPath::parse(edit.shape);
    if (!shape) return false;
    for (const auto& now : edits(world))
        if (now.material == edit.material && core::fold_case(now.shape) == core::fold_case(edit.shape)) return false;
    if (edit.material) {
        formats::ShapeMaterialFile data;
        if (!edit.bytes.empty()) data = formats::parse_shape_material(edit.bytes, renderer::shape_material_path(*shape).str());
        if (!data.ok()) return false;
        // Left as another shape's edits are when the next one is chosen.
        if (material_shape_ == shape->key()) material_shape_.clear();
        renderer::hold_shape_material(*shape, data);
        if (world.library) world.library->notify_changes({renderer::shape_material_path(*shape)});
        materials_left_.emplace_back(*shape, std::move(data));
    } else {
        formats::ShapeOverride data;
        if (!edit.bytes.empty()) data = formats::parse_shape_override(edit.bytes);
        if (edited_shape_ == shape->key()) edited_shape_.clear();
        renderer::hold_shape_override(*shape, data);
        if (world.library) world.library->notify_changes({renderer::shape_override_path(*shape)});
        looks_left_.emplace_back(*shape, std::move(data));
    }
    return true;
}

formats::ShapeOverride& Inspector::edited(const InspectorWorld& world, const core::VirtualPath& shape) {
    if (edited_shape_ != shape.key()) {
        if (look_dirty_ && edited_path_ && !edited_shape_.empty()) looks_left_.emplace_back(*edited_path_, std::move(edited_));
        auto left = take_left(looks_left_, shape);
        edited_shape_ = shape.key();
        edited_path_ = shape;
        dirty_ = look_dirty_ = left.has_value();
        edited_ = left ? std::move(*left) : world.vfs ? renderer::find_shape_override(*world.vfs, shape) : formats::ShapeOverride{};
        status_.clear();
    }
    return edited_;
}

void Inspector::apply_edit(const InspectorWorld& world, const core::VirtualPath& shape) {
    renderer::hold_shape_override(shape, edited_);
    if (world.library) world.library->notify_changes({renderer::shape_override_path(shape)});
}

void Inspector::save_edit(const InspectorWorld& world, const core::VirtualPath& shape) {
    std::string mod = trim(mod_);
    if (mod.empty()) mod = default_mod;
    if (mod.find_first_of("/\\:") != std::string::npos || mod == "." || mod == "..") {
        status_ = tr("The mod's name is a folder name, without slashes.");
        return;
    }
    const auto virtual_file = renderer::shape_override_path(shape).str();
    const fs::path relative = fs::path("MODS_OPENRTS") / from_utf8(mod) / from_utf8(virtual_file);
    const fs::path file = world.root / relative;
    std::error_code error;
    if (edited_.empty()) {
        fs::remove(file, error);
    } else {
        fs::create_directories(file.parent_path(), error);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << formats::write_shape_override(edited_);
        if (!out) {
            status_ = trf("Could not write %s", utf8(relative).c_str());
            return;
        }
    }
    const bool added = list_mod(world.root, mod);
    remember("inspector_mod", mod);
    dirty_ = look_dirty_ = false;
    status_ = edited_.empty() ? trf("Removed: %s", utf8(relative).c_str()) : trf("Saved: %s", utf8(relative).c_str());
    if (added) status_ += std::string("\n") + tr("The mod was added to openrts.ini: it is mounted from the next start (here the change is on already).");
}

formats::ShapeMaterialFile& Inspector::material_file(const InspectorWorld& world, const core::VirtualPath& shape) {
    if (material_shape_ != shape.key()) {
        if (material_dirty_ && material_path_ && !material_shape_.empty()) materials_left_.emplace_back(*material_path_, std::move(material_));
        auto left = take_left(materials_left_, shape);
        material_shape_ = shape.key();
        material_path_ = shape;
        material_ = left ? std::move(*left) : world.vfs ? renderer::find_shape_material(*world.vfs, shape) : formats::ShapeMaterialFile{};
        material_.error.clear();
        material_.warnings.clear();
        material_part_ = 0;
        material_dirty_ = left.has_value();
        material_status_.clear();
    }
    return material_;
}

void Inspector::apply_material(const InspectorWorld& world, const core::VirtualPath& shape) {
    renderer::hold_shape_material(shape, material_);
    if (world.library) world.library->notify_changes({renderer::shape_material_path(shape)});
}

void Inspector::save_material(const InspectorWorld& world, const core::VirtualPath& shape) {
    std::string mod = trim(mod_);
    if (mod.empty()) mod = default_mod;
    if (mod.find_first_of("/\\:") != std::string::npos || mod == "." || mod == "..") {
        material_status_ = tr("The mod's name is a folder name, without slashes.");
        return;
    }
    const auto virtual_file = renderer::shape_material_path(shape).str();
    const fs::path relative = fs::path("MODS_OPENRTS") / from_utf8(mod) / from_utf8(virtual_file);
    const fs::path file = world.root / relative;
    std::error_code error;
    if (material_.empty()) {
        fs::remove(file, error);
    } else {
        fs::create_directories(file.parent_path(), error);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << formats::write_shape_material(material_);
        if (!out) {
            material_status_ = trf("Could not write %s", utf8(relative).c_str());
            return;
        }
    }
    const bool added = list_mod(world.root, mod);
    remember("inspector_mod", mod);
    material_dirty_ = false;
    material_status_ = material_.empty() ? trf("Removed: %s", utf8(relative).c_str()) : trf("Saved: %s", utf8(relative).c_str());
    if (added) material_status_ += std::string("\n") + tr("The mod was added to openrts.ini: it is mounted from the next start (here the change is on already).");
}

void Inspector::draw(const InspectorWorld& world) {
#ifdef OPENRTS_HAS_IMGUI
    apply_lamp_requests(world);
    if (!open_) return;
    if (!objects_mode_ && !tree_claimed_) draw_tree(world);
    // (In the live world its properties are the Model window, not that place.)
    if (open_ && (objects_mode_ || !properties_claimed_)) draw_properties(world);
#else
    (void)world;
#endif
}

std::string Inspector::chosen_name(const InspectorWorld& world) const {
    const auto chosen = resolve(world);
    return chosen ? chosen->name : std::string{};
}

void Inspector::draw_tree(const InspectorWorld& world) {
#ifdef OPENRTS_HAS_IMGUI
    ImGui::SetNextWindowPos({16.0f, 96.0f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({380.0f, 560.0f}, ImGuiCond_FirstUseEver);
    // In the map editor: its Hierarchy, docked, never closed, in its look.
    const ui::look::Scope editor_look(editor_);
    if (editor_) ui::dockable_next_window();
    hud::push_window_style(20.0f, 16.0f, true);
    ImGui::SetNextWindowBgAlpha(0.96f);
    const std::string title = std::string(editor_ ? tr("Hierarchy") : tr("Inspector: the map's objects")) + "###inspector_tree";
    if (!ImGui::Begin(title.c_str(), editor_ ? nullptr : &open_, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        hud::pop_window_style();
        return;
    }
    hud::push_window_font();
    if (editor_) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", editor_picks_ ? tr("A click in the world chooses (the Edit tab)") : tr("In the Play tab clicks work the game"));
        ImGui::PopTextWrapPos();
    } else {
        ImGui::Checkbox(tr("Choose with a click in the world"), &picking_);
    }
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##inspector_filter", tr("Filter by name"), filter_, sizeof filter_);
    const std::string filter = lower(trim(filter_));
    const auto shown = [&](const std::string& name) { return filter.empty() || lower(name).find(filter) != std::string::npos; };
    ImGui::Separator();
    // In the editor's narrow column a long name scrolls sideways.
    ImGui::BeginChild("##inspector_tree_list", {}, ImGuiChildFlags_None, editor_ ? ImGuiWindowFlags_HorizontalScrollbar : ImGuiWindowFlags_None);
    // The world: the tiles around the camera, their objects by kind and name.
    if (world.instances) {
        std::map<std::pair<std::int32_t, std::int32_t>, std::vector<const renderer::StreamedInstance*>> tiles;
        std::size_t count = 0;
        for (const auto& instance : *world.instances) {
            if (instance.source_path.empty() || !shown(file_name(instance.source_path))) continue;
            tiles[{instance.world_tile_x, instance.world_tile_z}].push_back(&instance);
            ++count;
        }
        const bool chosen_world = selection_.kind == Selection::Kind::world;
        if (scroll_to_selection_ && chosen_world) ImGui::SetNextItemOpen(true);
        const std::string label = trf("World (%zu objects)", count) + "###inspector_world";
        if (ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            for (auto& [tile, objects] : tiles) {
                std::sort(objects.begin(), objects.end(), [](const auto* a, const auto* b) {
                    if (a->kind != b->kind) return a->kind < b->kind;
                    return a->source_path.key() < b->source_path.key();
                });
                const bool here = chosen_world && selection_.tile_x == tile.first && selection_.tile_z == tile.second;
                if (scroll_to_selection_ && here) ImGui::SetNextItemOpen(true);
                // The camera's tile in yellow, said in its label too.
                const bool camera_in = world.camera_tile && *world.camera_tile == tile;
                const std::string tile_label = (camera_in ? trf("Tile %d, %d (%zu), the camera is here", tile.first, tile.second, objects.size())
                                                          : trf("Tile %d, %d (%zu)", tile.first, tile.second, objects.size()))
                    + "###tile" + std::to_string(tile.first) + "_" + std::to_string(tile.second);
                if (camera_in) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{1.0f, 0.85f, 0.25f, 1.0f});
                const bool tile_open = ImGui::TreeNode(tile_label.c_str());
                if (camera_in) ImGui::PopStyleColor();
                if (!tile_open) continue;
                for (const auto* object : objects) {
                    const bool selected = here && selection_.uid == object->uid;
                    const std::string item = file_name(object->source_path) + "  [" + kind_name(object->kind) + "]##obj"
                        + std::to_string(tile.first) + "_" + std::to_string(tile.second) + "_" + std::to_string(object->uid);
                    if (ImGui::Selectable(item.c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick)) {
                        selection_ = {.kind = Selection::Kind::world, .tile_x = tile.first, .tile_z = tile.second, .uid = object->uid};
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) fly_to(world);
                    }
                    if (selected && scroll_to_selection_) ImGui::SetScrollHereY(0.4f);
                }
                ImGui::TreePop();
            }
            ImGui::TreePop();
        }
    }
    // The trains, their cars in order.
    if (world.trains) {
        const auto trains = world.trains->summaries();
        const bool chosen_car = selection_.kind == Selection::Kind::car;
        if (scroll_to_selection_ && chosen_car) ImGui::SetNextItemOpen(true);
        const std::string label = trf("Trains (%zu)", trains.size()) + "###inspector_trains";
        if (ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            for (const auto& train : trains) {
                const bool here = chosen_car && selection_.train == train.id;
                if (scroll_to_selection_ && here) ImGui::SetNextItemOpen(true);
                const std::string train_label = train.name + "  (" + role_name(train.role) + ", " + trf("%zu cars", train.cars) + ")###train"
                    + std::to_string(train.id);
                if (!ImGui::TreeNode(train_label.c_str())) continue;
                const auto cars = world.trains->inspected_cars(train.id);
                for (const auto& car : cars) {
                    if (!shown(car.name)) continue;
                    const bool selected = here && selection_.car == car.index;
                    const std::string item = std::to_string(car.index + 1) + ". " + car.name + "##car" + std::to_string(train.id) + "_"
                        + std::to_string(car.index);
                    if (ImGui::Selectable(item.c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick)) {
                        selection_ = {.kind = Selection::Kind::car, .train = train.id, .car = car.index};
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) fly_to(world);
                    }
                    if (selected && scroll_to_selection_) ImGui::SetScrollHereY(0.4f);
                }
                ImGui::TreePop();
            }
            ImGui::TreePop();
        }
    }
    scroll_to_selection_ = false;
    ImGui::EndChild();
    hud::pop_window_font();
    ImGui::End();
    hud::pop_window_style();
#else
    (void)world;
#endif
}

void Inspector::draw_properties(const InspectorWorld& world) {
#ifdef OPENRTS_HAS_IMGUI
    ImGui::SetNextWindowPos({412.0f, 96.0f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({520.0f, 560.0f}, ImGuiCond_FirstUseEver);
    const ui::look::Scope editor_look(editor_);
    if (editor_) ui::dockable_next_window();
    hud::push_window_style(20.0f, 16.0f, true);
    ImGui::SetNextWindowBgAlpha(0.96f);
    // The editor's live world: the Model window beside its own Inspector.
    const std::string title = objects_mode_ ? std::string(tr("Model")) + "###inspector_model"
                                            : std::string(editor_ ? tr("Inspector") : tr("Inspector: properties")) + "###inspector_properties";
    // A narrow window (the editor's dock): the text wraps, the button rows
    // break; what cannot (a wide table) scrolls sideways.
    if (!ImGui::Begin(title.c_str(), editor_ ? nullptr : &open_, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGui::End();
        hud::pop_window_style();
        return;
    }
    hud::push_window_font();
    const auto chosen = resolve(world);
    if (!chosen) {
        ImGui::TextWrapped("%s", objects_mode_ ? tr("Choose a world object with a model: its lamps and materials show here.")
                                               : tr("Nothing is chosen: choose an object in the tree, or click it in the world."));
        hud::pop_window_font();
        ImGui::End();
        hud::pop_window_style();
        return;
    }
    ImGui::PushTextWrapPos(ui::wrap_pos_here());
    ImGui::TextUnformatted(chosen->name.c_str());
    ui::same_line_for(tr("Go to"));
    if (ImGui::SmallButton(tr("Go to"))) fly_to(world);
    const auto* model = world.library ? world.library->find(chosen->shape) : nullptr;
    if (ImGui::BeginTable("##inspector_props", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable,
                          {ui::visible_width(), 0.0f})) {
        ImGui::TableSetupColumn(tr("Property"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(tr("Value"), ImGuiTableColumnFlags_WidthStretch);
        const auto row = [](const char* name, const std::string& value) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(name);
            ImGui::TableSetColumnIndex(1);
            ImGui::TextWrapped("%s", value.c_str());
        };
        char text[256];
        if (const auto* instance = chosen->instance) {
            row(tr("Kind"), kind_name(instance->kind));
            row("UiD", std::to_string(instance->uid));
            std::snprintf(text, sizeof text, "%d, %d", instance->world_tile_x, instance->world_tile_z);
            row(tr("World tile"), text);
            const auto& p = instance->position;
            std::snprintf(text, sizeof text, "%s %d, %d: %.2f, %.2f, %.2f", tr("tile"), p.tile_x, p.tile_z, p.x, p.y, p.z);
            row(tr("Position"), text);
            std::snprintf(text, sizeof text, "0x%X / 0x%X", instance->collide_flags, instance->static_flags);
            row(tr("Collide / static flags"), text);
            if (world.trains) {
                // Off: the engineer walks through it, a sliding car passes it.
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(tr("Collision"));
                ImGui::TableSetColumnIndex(1);
                bool collides = world.trains->object_collides(instance->world_tile_x, instance->world_tile_z, instance->uid);
                if (ui::wrapped_checkbox(tr("a walker and a sliding car stop at it"), &collides))
                    world.trains->set_object_collides(instance->world_tile_x, instance->world_tile_z, instance->uid, collides);
            }
        } else if (selection_.kind == Selection::Kind::car && world.trains) {
            const auto cars = world.trains->inspected_cars(selection_.train);
            if (selection_.car < cars.size()) {
                const auto& car = cars[selection_.car];
                std::string train_name;
                for (const auto& train : world.trains->summaries())
                    if (train.id == selection_.train) train_name = train.name;
                std::snprintf(text, sizeof text, "%s, %zu / %zu", train_name.c_str(), car.index + 1, cars.size());
                row(tr("Train, car"), text);
                row(tr("Kind"), car.engine ? tr("locomotive (.eng)") : tr("car (.wag)"));
                row(tr("File"), car.file);
                row(tr("Mass"), trf("%.1f t", car.mass / 1000.0f));
                row(tr("Size (W x H x L)"), trf("%.2f x %.2f x %.2f m", car.width, car.height, car.length));
                if (!car.library.empty()) row(tr("DLL"), car.library);
            }
        }
        row(tr("Shape"), chosen->shape.str());
        if (world.vfs) {
            if (const auto origin = world.vfs->origin(chosen->shape)) {
                row(tr("Shape from"), origin->source_name + "  (" + utf8(origin->location) + ")");
            }
            if (const auto origin = world.vfs->origin(renderer::shape_override_path(chosen->shape))) {
                row(tr("Override from"), origin->source_name);
            }
        }
        if (model) {
            const auto b = model->bounds();
            row(tr("Box (X x Y x Z)"), trf("%.2f x %.2f x %.2f m", b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z));
            std::string levels = std::to_string((std::max)(model->level_distances().size(), std::size_t{1}));
            if (!model->level_distances().empty()) {
                levels += ":";
                for (const auto distance : model->level_distances()) levels += " " + std::to_string(static_cast<int>(distance));
                levels += std::string(" ") + tr("m");
            }
            row(tr("Distance levels"), levels);
        } else {
            row(tr("Model"), tr("not loaded"));
        }
        ImGui::EndTable();
    }
    draw_lamps(world, chosen->shape);
    draw_materials(world, chosen->shape);
    draw_pbr_material(world, chosen->shape);
    hud::pop_window_font();
    ImGui::End();
    hud::pop_window_style();
#else
    (void)world;
#endif
}

void Inspector::draw_materials(const InspectorWorld& world, const core::VirtualPath& shape) {
#ifdef OPENRTS_HAS_IMGUI
    if (!ImGui::CollapsingHeader(tr("Materials"), ImGuiTreeNodeFlags_DefaultOpen)) return;
    auto* model = world.library ? world.library->find(shape) : nullptr;
    if (!model) {
        ImGui::TextDisabled("%s", tr("The shape is not loaded."));
        return;
    }
    auto& over = edited(world, shape);
    // The whole shape: its night textures (TEXTURES\NIGHT) at night or not.
    bool night = !over.night_textures || *over.night_textures;
    if (ui::wrapped_checkbox(tr("Its night textures at night (TEXTURES\\NIGHT)"), &night)) {
        over.night_textures = night ? std::nullopt : std::optional<bool>{false};
        dirty_ = look_dirty_ = true;
        apply_edit(world, shape);
    }
    ImGui::TextDisabled("%s", tr("Off: the day's textures at night too."));
    ImGui::TextWrapped("%s", tr("FullBright shines by itself; ticked, it is lit as an ordinary material."));
    // The parts (primitive states) with the same texture, shader and light
    // are one row with their count: a shape of a hundred animated pieces
    // (Novokuznetsk's mdd_ScBB1.s, 301 parts of 4 textures) read as 301
    // textures, a row each.
    struct Group {
        const renderer::ModelPrimitive* first = nullptr;
        std::int32_t light = 0; // as drawn now (the edit's, else the shape's)
        std::vector<std::uint32_t> indices;
    };
    std::vector<Group> groups;
    std::set<std::string> images;
    for (const auto& primitive : model->primitives()) {
        if (!primitive.image.empty()) images.insert(primitive.image);
        const auto* entry = over.find(primitive.index);
        const auto now = entry && entry->light_material ? *entry->light_material : primitive.shape_light_material;
        const auto same = std::find_if(groups.begin(), groups.end(), [&](const Group& g) {
            return g.first->image == primitive.image && g.first->shader == primitive.shader
                && g.first->shape_light_material == primitive.shape_light_material && g.light == now;
        });
        if (same != groups.end()) {
            same->indices.push_back(primitive.index);
        } else {
            groups.push_back({.first = &primitive, .light = now, .indices = {primitive.index}});
        }
    }
    ImGui::TextUnformatted(trf("%zu textures, %zu parts (primitives)", images.size(), model->primitives().size()).c_str());
    const auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY;
    const float height = (std::min)(ImGui::GetTextLineHeightWithSpacing() * (static_cast<float>(groups.size()) + 1.5f), 280.0f);
    // The narrow columns as wide as their text; below 480 px the table
    // scrolls sideways rather than cutting the textures' names.
    const float shown = ui::visible_width();
    if (ImGui::BeginTable("##inspector_materials", 5, flags | ImGuiTableFlags_ScrollX, {shown, height}, (std::max)(shown, 480.0f))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Parts"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(tr("Texture"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("Shader"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("Light"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(tr("Lit as ordinary"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (const auto& group : groups) {
            const auto& primitive = *group.first;
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            // One part: its number; several: how many, the first and the last.
            if (group.indices.size() == 1) {
                ImGui::Text("%u", primitive.index);
            } else {
                ImGui::Text("%zu (%u..%u)", group.indices.size(), group.indices.front(), group.indices.back());
            }
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(primitive.image.empty() ? "-" : primitive.image.c_str());
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(primitive.shader.c_str());
            ImGui::TableSetColumnIndex(3);
            std::string light = light_name(group.light);
            if (group.light != primitive.shape_light_material) light += " (" + light_name(primitive.shape_light_material) + ")";
            ImGui::TextUnformatted(light.c_str());
            ImGui::TableSetColumnIndex(4);
            const bool edited_now = group.light != primitive.shape_light_material;
            if (primitive.shape_light_material != -8 && !edited_now) {
                ImGui::TextDisabled("-");
                continue;
            }
            // The whole group at once.
            bool lit = group.light == -5;
            const std::string id = "##lit" + std::to_string(primitive.index);
            if (ImGui::Checkbox(id.c_str(), &lit)) {
                for (const auto index : group.indices)
                    over.set_light_material(index, primitive.image, lit ? std::optional<std::int32_t>{-5} : std::nullopt);
                dirty_ = look_dirty_ = true;
                apply_edit(world, shape);
            }
        }
        ImGui::EndTable();
    }
    ImGui::TextUnformatted(tr("Mod (MODS_OPENRTS):"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputText("##inspector_mod", mod_, sizeof mod_);
    ImGui::BeginDisabled(!dirty_);
    if (ImGui::Button(tr("Save to the mod"))) save_edit(world, shape);
    ui::same_line_for(tr("Undo the changes"));
    if (ImGui::Button(tr("Undo the changes"))) {
        renderer::hold_shape_override(shape, std::nullopt);
        if (world.library) world.library->notify_changes({renderer::shape_override_path(shape)});
        edited_shape_.clear();
        look_dirty_ = false;
    }
    ImGui::EndDisabled();
    if (dirty_) {
        ui::same_line_for(tr("not saved"));
        ImGui::TextColored({1.0f, 0.75f, 0.3f, 1.0f}, "%s", tr("not saved"));
    }
    if (!status_.empty()) ImGui::TextWrapped("%s", status_.c_str());
#else
    (void)world;
    (void)shape;
#endif
}

void Inspector::draw_pbr_material(const InspectorWorld& world, const core::VirtualPath& shape) {
#ifdef OPENRTS_HAS_IMGUI
    if (!ImGui::CollapsingHeader(tr("PBR material (openRTS)"))) return;
    auto* model = world.library ? world.library->find(shape) : nullptr;
    if (!model || model->primitives().empty()) {
        ImGui::TextDisabled("%s", tr("The shape is not loaded."));
        return;
    }
    ImGui::TextWrapped("%s", tr("The numbers are written to the shape's file in the mod."));
    for (const auto& message : model->material_messages()) ImGui::TextColored({1.0f, 0.75f, 0.3f, 1.0f}, "%s", message.c_str());
    auto& file = material_file(world, shape);
    const auto& primitives = model->primitives();
    if (material_part_ >= primitives.size()) material_part_ = 0;
    const auto label = [&](const renderer::ModelPrimitive& p) {
        std::string text = std::to_string(p.index) + "  " + (p.image.empty() ? std::string("-") : p.image);
        if (!p.name.empty()) text += "  \"" + p.name + "\"";
        if (!p.matrix.empty()) text += "  " + p.matrix;
        return text;
    };
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo("##material_part", label(primitives[material_part_]).c_str())) {
        for (std::uint32_t i = 0; i < primitives.size(); ++i) {
            if (ImGui::Selectable(label(primitives[i]).c_str(), i == material_part_)) material_part_ = i;
        }
        ImGui::EndCombo();
    }
    const auto& part = primitives[material_part_];
    const auto& m = part.material;
    // Where a field came from: the last layer that sets it, else RTS.
    const auto source = [&](auto field) -> std::string {
        std::string from = tr("RTS");
        for (const auto& [layer, patch] : part.material_layers) {
            if (field(patch)) from = tr(formats::layer_name(layer));
        }
        return from;
    };
    // A map's file, "uv 1" after it on the model's second UV set.
    const auto map_text = [](const std::optional<formats::MaterialMap>& map) {
        return map ? map->path + (map->uv == 1 ? "  uv 1" : "") : std::string("-");
    };
    if (ImGui::BeginTable("##pbr_material", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV, {ui::visible_width(), 0.0f})) {
        ImGui::TableSetupColumn(tr("Field"), ImGuiTableColumnFlags_WidthFixed, 150.0f);
        ImGui::TableSetupColumn(tr("Value"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("From"), ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableHeadersRow();
        const auto row = [](const char* field, const std::string& value, const std::string& from) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(field);
            ImGui::TableSetColumnIndex(1);
            // Wrapped at the column's edge (a long path, the mask's layers).
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(value.c_str());
            ImGui::PopTextWrapPos();
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(from.c_str());
        };
        char text[128];
        std::snprintf(text, sizeof text, "%.2f", m.roughness);
        row(tr("roughness"), text, source([](const auto& p) { return p.roughness.has_value() || p.orm.has_value() || p.roughness_map.has_value(); }));
        std::snprintf(text, sizeof text, "%.2f", m.metallic);
        row(tr("metallic"), text, source([](const auto& p) { return p.metallic.has_value() || p.orm.has_value() || p.metallic_map.has_value(); }));
        std::snprintf(text, sizeof text, "%.2f", m.specular);
        row(tr("specular (reflection's share)"), text, source([](const auto& p) { return p.specular.has_value() || p.orm.has_value(); }));
        std::snprintf(text, sizeof text, "%.2f %.2f %.2f %.2f", m.base_color_factor[0], m.base_color_factor[1], m.base_color_factor[2],
                      m.base_color_factor[3]);
        row(tr("base colour factor"), text, source([](const auto& p) { return p.base_color_factor.has_value(); }));
        row(tr("base colour map"), map_text(m.base_color), source([](const auto& p) { return p.base_color.has_value(); }));
        row(tr("ORM map"), m.packed_maps() ? map_text(m.orm) + " (" + formats::layout_name(m.layout) + ")" : std::string("-"),
            source([](const auto& p) { return p.orm.has_value() || p.ao_map.has_value() || p.roughness_map.has_value() || p.metallic_map.has_value(); }));
        std::snprintf(text, sizeof text, " (%s, x %.2f)", formats::normal_y_name(m.normal_y), m.normal_strength);
        row(tr("normal map"), m.normal ? map_text(m.normal) + text : std::string("-"), source([](const auto& p) { return p.normal.has_value(); }));
        std::snprintf(text, sizeof text, "%.2f %.2f %.2f x %.1f", m.emissive_factor[0], m.emissive_factor[1], m.emissive_factor[2], m.emissive_strength);
        row(tr("emission"), (m.emissive ? map_text(m.emissive) + "  " : std::string()) + text,
            source([](const auto& p) { return p.emissive.has_value() || p.emissive_factor.has_value() || p.emissive_strength.has_value(); }));
        // The mask's layers: each one's name (else its number), channel and
        // strength, after the mask's file.
        std::string layers = m.mask && !m.layers.empty() ? map_text(m.mask) + ":" : std::string("-");
        if (m.mask) {
            for (std::size_t i = 0; i < m.layers.size(); ++i) {
                static constexpr const char* channels[]{"r", "g", "b", "a"};
                const auto& layer = m.layers[i];
                std::snprintf(text, sizeof text, " %s %s x %.2f;", layer.name.empty() ? std::to_string(i + 1).c_str() : layer.name.c_str(),
                              channels[static_cast<int>(layer.channel)], layer.strength);
                layers += text;
            }
        }
        row(tr("mask layers"), layers, source([](const auto& p) { return p.mask.has_value() || p.layers.has_value(); }));
        ImGui::EndTable();
    }
    // The inspector's numbers: an entry of the shape's file for this part,
    // by its steadiest selector (name, else image and node, else index).
    std::vector<formats::PrimitiveSignature> signatures;
    signatures.reserve(primitives.size());
    for (const auto& p : primitives) {
        signatures.push_back({.index = p.index, .name = p.name, .image = p.image, .shader = p.shader, .matrix = p.matrix,
                              .light_material = p.light_material});
    }
    const auto selector = formats::stable_selector(signatures, part.index);
    auto entry = std::find_if(file.primitives.begin(), file.primitives.end(), [&](const auto& e) { return e.match == selector; });
    float roughness = m.roughness, metallic = m.metallic, specular = m.specular;
    bool changed = false;
    ImGui::SetNextItemWidth(200.0f);
    changed |= slider_with_input(tr("Roughness (0 mirror .. 1 matte)"), &roughness, 0.0f, 1.0f, "%.2f", "%.2f");
    ImGui::SetNextItemWidth(200.0f);
    changed |= slider_with_input(tr("Metallic (0 paint, glass .. 1 bare metal)"), &metallic, 0.0f, 1.0f, "%.2f", "%.2f");
    ImGui::SetNextItemWidth(200.0f);
    changed |= slider_with_input(tr("Reflection's share (specular)"), &specular, 0.0f, 1.0f, "%.2f", "%.2f");
    if (changed) {
        if (entry == file.primitives.end()) {
            file.primitives.push_back({.match = selector});
            entry = std::prev(file.primitives.end());
        }
        // With a map the number is its factor: set as shown.
        entry->patch.roughness = roughness;
        entry->patch.metallic = metallic;
        entry->patch.specular = specular;
        material_dirty_ = true;
        apply_material(world, shape);
    }
    if (entry != file.primitives.end()) {
        std::string text = tr("This part's entry in the shape's file:");
        if (selector.name) text += " name \"" + *selector.name + "\"";
        if (selector.image) text += " image \"" + *selector.image + "\"";
        if (selector.matrix) text += " matrix \"" + *selector.matrix + "\"";
        if (selector.index) text += " index " + std::to_string(*selector.index);
        ImGui::TextDisabled("%s", text.c_str());
        if (ImGui::Button(tr("Remove this part's entry"))) {
            file.primitives.erase(entry);
            material_dirty_ = true;
            apply_material(world, shape);
        }
    }
    ImGui::BeginDisabled(!material_dirty_);
    if (ImGui::Button(tr("Save the material to the mod"))) save_material(world, shape);
    ui::same_line_for(tr("Undo the material's changes"));
    if (ImGui::Button(tr("Undo the material's changes"))) {
        renderer::hold_shape_material(shape, std::nullopt);
        if (world.library) world.library->notify_changes({renderer::shape_material_path(shape)});
        material_shape_.clear();
        material_dirty_ = false;
    }
    ImGui::EndDisabled();
    if (material_dirty_) {
        ui::same_line_for(tr("not saved"));
        ImGui::TextColored({1.0f, 0.75f, 0.3f, 1.0f}, "%s", tr("not saved"));
    }
    if (!material_status_.empty()) ImGui::TextWrapped("%s", material_status_.c_str());
#else
    (void)world;
    (void)shape;
#endif
}

} // namespace openrts::viewer
