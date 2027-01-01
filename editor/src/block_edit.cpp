// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "block_edit.hpp"

#include "fill_ui.hpp"
#include "material_library.hpp"
#include "material_window.hpp"
#include "objects.hpp"
#include "picture_aside.hpp"
#include "project_work.hpp"

#include <openrts/assets/block_model.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/material.hpp>
#include <openrts/project/block_models.hpp>
#include <openrts/project/materials.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui_internal.h>
// (after imgui)
#include <ImGuizmo.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <set>

#include <glm/gtc/matrix_transform.hpp>

namespace openrts::editor {

using ui::tr;
using ui::trf;
namespace json5 = core::json5;
namespace look = ui::look;
namespace fs = std::filesystem;

namespace {

constexpr float corner_reach = 10.0f, edge_reach = 8.0f; // px at 100 %
constexpr double same_place = 1e-4;                      // m: the corners held, by the block's now

[[nodiscard]] double snapped(const double value, const double step) { return step > 0.0 ? std::round(value / step) * step : value; }

[[nodiscard]] std::string refusal_text(const scene::BlockRefusal why) {
    switch (why) {
    case scene::BlockRefusal::none: return {};
    case scene::BlockRefusal::gone: return tr("Nothing would be left of the block");
    case scene::BlockRefusal::hollow: return tr("The block would bend inwards: it is always convex");
    case scene::BlockRefusal::round: return tr("A round side has no corners: make the sides flat first");
    case scene::BlockRefusal::many: return tr("Too many faces for one block");
    case scene::BlockRefusal::size: return tr("A block is from 1 mm to 1000 m");
    }
    return {};
}

// "0.25", "1".
[[nodiscard]] std::string metres_text(const double metres) {
    char text[32];
    std::snprintf(text, sizeof text, "%g", metres);
    return text;
}

[[nodiscard]] float to_segment(const ImVec2 p, const ImVec2 a, const ImVec2 b) {
    const ImVec2 d{b.x - a.x, b.y - a.y};
    const float length = d.x * d.x + d.y * d.y;
    const float t = length > 0.0f ? std::clamp(((p.x - a.x) * d.x + (p.y - a.y) * d.y) / length, 0.0f, 1.0f) : 0.0f;
    return std::hypot(p.x - a.x - d.x * t, p.y - a.y - d.y * t);
}

} // namespace

// Where a block is drawn, or a cut's line: a plane through a face of a block,
// in that block's axes from its low corner; the ground's, in its tile's.
struct BlockEdit::Plane {
    glm::dvec3 origin{0.0};
    glm::dquat turn{1.0, 0.0, 0.0, 0.0};
    int up = 1; // the axis out of it
    double sign = 1.0, base = 0.0;
    [[nodiscard]] std::array<int, 2> across() const { return up == 1 ? std::array{0, 2} : up == 0 ? std::array{2, 1} : std::array{0, 1}; }
    [[nodiscard]] glm::dvec3 local(const glm::dvec3& scene) const { return glm::conjugate(turn) * (scene - origin); }
    [[nodiscard]] glm::dvec3 scene(const glm::dvec3& local) const { return origin + turn * local; }
    [[nodiscard]] glm::dvec3 normal() const {
        glm::dvec3 n{0.0};
        n[up] = sign;
        return turn * n;
    }
    [[nodiscard]] std::optional<glm::dvec3> meets(const PictureView::Ray& ray) const {
        glm::dvec3 on{0.0};
        on[up] = base;
        const auto n = normal();
        const double towards = glm::dot(n, ray.along);
        if (std::abs(towards) < 1e-4) return std::nullopt;
        const double t = glm::dot(n, scene(on) - ray.from) / towards;
        if (!(t > 0.0) || t > 5000.0) return std::nullopt;
        return local(ray.from + ray.along * t);
    }
    [[nodiscard]] glm::dvec3 snap(glm::dvec3 at, const double step) const {
        for (const int k : across()) at[k] = snapped(at[k], step);
        at[up] = base;
        return at;
    }
};

// A block being drawn: its base from one corner to the other, then its height.
struct BlockEdit::Draft {
    Plane plane;
    glm::dvec3 a{0.0}, b{0.0};
    double height = 0.0;
    bool rising = false, held = true;
    [[nodiscard]] std::pair<glm::dvec3, glm::dvec3> box() const {
        auto low = glm::min(a, b), high = glm::max(a, b);
        const double top = plane.base + plane.sign * height;
        low[plane.up] = (std::min)(plane.base, top);
        high[plane.up] = (std::max)(plane.base, top);
        return {low, high};
    }
    [[nodiscard]] bool wide() const {
        const auto k = plane.across();
        return std::abs(a[k[0]] - b[k[0]]) >= 0.01 - 1e-9 && std::abs(a[k[1]] - b[k[1]]) >= 0.01 - 1e-9;
    }
};

// A face held by the mouse, or a new block pulled out of it.
struct BlockEdit::Pull {
    ObjectKey key;
    std::size_t face = 0;
    bool out = false; // a new block
    scene::BlockShape start;
    scene::BlockGeometry geometry;
    glm::dmat4 at{1.0};
    glm::dvec3 place{0.0}, normal{0.0, 1.0, 0.0}; // of the scene
    double by = 0.0;
    std::optional<ObjectKey> made;
    // The face's own metres for `by` of the scene's.
    [[nodiscard]] double own(const double metres) const {
        const auto moved = glm::inverse(glm::dmat3(at)) * (normal * metres);
        return face < start.faces.size() ? glm::dot(moved, glm::normalize(start.faces[face].normal)) : (metres < 0.0 ? -1.0 : 1.0) * glm::length(moved);
    }
};

// Corners held by the arrows.
struct BlockEdit::Shift {
    ObjectKey key;
    scene::BlockShape start;
    scene::BlockGeometry geometry;
    glm::dmat4 at{1.0};
    std::vector<glm::dvec3> points; // held ones, as they were
    glm::dvec3 middle{0.0}, by{0.0};
};

// A line over a face: the plane goes through it straight into the block.
struct BlockEdit::Cut {
    ObjectKey key;
    std::size_t face = 0;
    Plane plane;
    glm::dvec3 a{0.0}, b{0.0};
    bool held = true;
    [[nodiscard]] bool long_enough() const { return glm::distance(a, b) >= 0.01 - 1e-9; }
    // In the block's metres.
    [[nodiscard]] std::pair<glm::dvec3, double> through(const glm::dmat4& at) const {
        const auto into = glm::inverse(at);
        const auto p = [&](const glm::dvec3& scene) { return glm::dvec3(into * glm::dvec4(scene, 1.0)); };
        const auto first = p(plane.scene(a)), second = p(plane.scene(b)), deep = p(plane.scene(a) - plane.normal());
        const auto normal = glm::normalize(glm::cross(second - first, deep - first));
        return {normal, glm::dot(normal, first)};
    }
};

BlockEdit::BlockEdit(ObjectsEditor& objects, BlockTools& blocks, MaterialWindow& materials) : objects_(objects), blocks_(blocks), materials_(materials) {}
BlockEdit::~BlockEdit() = default;

World& BlockEdit::world() const { return objects_.world(); }

bool BlockEdit::may_change(const ObjectKey& key) const {
    const auto* object = world().find(key);
    return object && object->get<scene::Block>() && world().why_fixed(key).empty();
}

std::optional<ObjectKey> BlockEdit::chosen() const {
    auto& w = world();
    if (!w.active() || w.choice().size() != 1 || !may_change(w.choice().front())) return std::nullopt;
    return w.choice().front();
}

std::vector<ObjectKey> BlockEdit::chosen_blocks() const {
    std::vector<ObjectKey> out;
    std::set<ObjectKey> seen;
    for (const auto& key : world().choice()) {
        std::vector<const scene::Object*> stack{world().find(key)};
        while (!stack.empty()) {
            const auto* object = stack.back();
            stack.pop_back();
            if (!object) continue;
            const auto children = object->children();
            stack.insert(stack.end(), children.begin(), children.end());
            const ObjectKey own{key.scene, object->id()};
            if (object->get<scene::Block>() && seen.insert(own).second) out.push_back(own);
        }
    }
    return out;
}

double BlockEdit::step() const { return ImGui::GetIO().KeyCtrl ? 0.01 : grid_; }

void BlockEdit::set_mode(const BlockMode mode) {
    if (mode_ == mode) return;
    drop();
    points_.reset();
    refusal_.clear();
    mode_ = mode;
}

void BlockEdit::set_grid(const double step) {
    grid_ = *std::min_element(block_grids.begin(), block_grids.end(), [&](const double a, const double b) { return std::abs(a - step) < std::abs(b - step); });
}

void BlockEdit::update(const BlockFrame& frame, ProjectWork* work) {
    frame_ = frame;
    work_ = work;
    has_mouse_ = false;
    gizmo_over_ = false;
    if (!world().active()) {
        draft_.reset();
        pulled_.reset();
        shifted_.reset();
        cut_.reset();
        points_.reset();
        waiting_.clear();
        return;
    }
    if (frame.tab != Tab::edit || frame.tool != Tool::block) {
        drop();
        points_.reset();
        refusal_.clear();
    }
    // Something else ended the step.
    if (!world().stepping() && ((pulled_ && pulled_->by != 0.0) || (shifted_ && shifted_->by != glm::dvec3{0.0}))) {
        pulled_.reset();
        shifted_.reset();
    }
    if (points_ && !may_change(points_->first)) points_.reset();
    if (cut_ && !may_change(cut_->key)) cut_.reset();
    if (pulled_ && !may_change(pulled_->key)) pulled_.reset();
    place_saved();
}

void BlockEdit::shortcuts(const bool picture) {
    if (frame_.tool != Tool::block || !picture || ImGui::GetIO().WantTextInput) return;
    const auto at = std::find(block_grids.begin(), block_grids.end(), grid_);
    if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket) && at != block_grids.begin() && at != block_grids.end()) grid_ = *(at - 1);
    if (ImGui::IsKeyPressed(ImGuiKey_RightBracket) && at != block_grids.end() && at + 1 != block_grids.end()) grid_ = *(at + 1);
}

// What was begun is not there any more.
void BlockEdit::drop() {
    draft_.reset();
    cut_.reset();
    const bool step = (pulled_ && pulled_->by != 0.0) || (shifted_ && shifted_->by != glm::dvec3{0.0});
    if (shifted_) {
        if (points_ && points_->first == shifted_->key) points_->second = shifted_->points;
        gizmo_dropped_ = true; // till the button is let go
    }
    pulled_.reset();
    shifted_.reset();
    if (step && world().stepping()) world().cancel();
}

bool BlockEdit::escape() {
    if (frame_.tool != Tool::block) return false;
    refusal_.clear();
    if (draft_ || pulled_ || shifted_ || cut_) {
        drop();
        return true;
    }
    if (points_) {
        points_.reset();
        return true;
    }
    return false;
}

void BlockEdit::refuse(const scene::BlockRefusal why) {
    refusal_ = refusal_text(why);
    refused_at_ = ImGui::GetTime();
}

std::string BlockEdit::tool_line() const {
    if (!refusal_.empty() && ImGui::GetTime() - refused_at_ < 4.0) return refusal_;
    std::string words;
    switch (mode_) {
    case BlockMode::draw:
        if (draft_ && draft_->rising) words = tr("Up: the height, a click ends");
        else if (draft_) words = tr("The other corner of the base");
        else words = tr("Drag the base, then move up for the height");
        break;
    case BlockMode::faces: words = tr("Drag a face; with Shift a new block comes out of it"); break;
    case BlockMode::edges: words = tr("Click an edge, Shift adds one; drag the arrows"); break;
    case BlockMode::corners: words = tr("Click a corner, Shift adds one; drag the arrows"); break;
    case BlockMode::cut: words = tr("Drag a line over a face: the cut goes straight in"); break;
    }
    return trf("Grid %s m", metres_text(grid_).c_str()) + ". " + words;
}

// ---- Shapes -------------------------------------------------------------------

void BlockEdit::set_shape(const ObjectKey& key, scene::BlockShape shape) {
    auto* object = world().find(key);
    auto* block = object ? object->get<scene::Block>() : nullptr;
    if (!block) return;
    static_cast<scene::BlockShape&>(*block) = std::move(shape);
    world().changed(key.scene);
}

std::vector<ObjectKey> BlockEdit::put_beside(const ObjectKey& key, const std::span<const scene::BlockShape> shapes) {
    std::vector<ObjectKey> out;
    for (const auto& shape : shapes) {
        const auto made = world().duplicate(std::span(&key, 1), false);
        if (made.empty()) continue;
        // (Its own things - a lamp on it - are not made twice.)
        std::vector<ObjectKey> under;
        for (const auto* child : world().find(made.front())->children()) under.push_back({made.front().scene, child->id()});
        for (const auto& child : under) world().drop(child);
        set_shape(made.front(), shape);
        out.push_back(made.front());
    }
    return out;
}

glm::dvec3 BlockEdit::settle(const ObjectKey& key) {
    auto& w = world();
    auto* object = w.find(key);
    const auto* block = object ? object->get<scene::Block>() : nullptr;
    const auto pose = block ? w.route_pose(key) : std::nullopt;
    if (!pose || !object->children().empty()) return glm::dvec3{0.0};
    const auto g = scene::block_geometry(*block);
    if (!g.ok()) return glm::dvec3{0.0};
    const glm::dvec3 to{(g.low.x + g.high.x) * 0.5, g.low.y, (g.low.z + g.high.z) * 0.5};
    if (glm::length(to) < 1e-9) return glm::dvec3{0.0};
    scene::BlockShape shape = *block;
    scene::move_block(shape, -to);
    auto there = *pose;
    there.position += glm::normalize(glm::dquat(pose->rotation)) * (glm::dvec3(pose->scale) * to);
    set_shape(key, std::move(shape));
    w.set_route_pose(key, there);
    return to;
}

namespace {

// An object after a commit: in another tile, perhaps.
[[nodiscard]] ObjectKey now(const World& world, const ObjectKey& key) {
    const auto it = world.moved().find(key);
    return it == world.moved().end() ? key : it->second;
}

} // namespace

std::string BlockEdit::move_face(const ObjectKey& key, const std::size_t face, const double by) {
    if (!may_change(key)) return world().why_fixed(key);
    scene::BlockShape shape = *world().find(key)->get<scene::Block>();
    if (const auto why = scene::move_face(shape, face, by); why != scene::BlockRefusal::none) return refusal_text(why);
    world().touch(key);
    set_shape(key, std::move(shape));
    settle(key);
    world().commit(tr("Move a face"));
    return {};
}

std::string BlockEdit::move_corners(const ObjectKey& key, const std::span<const glm::dvec3> points) {
    if (!may_change(key)) return world().why_fixed(key);
    scene::BlockShape shape = *world().find(key)->get<scene::Block>();
    if (const auto why = scene::move_corners(shape, scene::block_geometry(shape), points); why != scene::BlockRefusal::none) return refusal_text(why);
    world().touch(key);
    set_shape(key, std::move(shape));
    settle(key);
    world().commit(tr("Move corners"));
    return {};
}

std::string BlockEdit::make_flat(const ObjectKey& key) {
    if (!may_change(key)) return world().why_fixed(key);
    scene::BlockShape shape = *world().find(key)->get<scene::Block>();
    if (const auto why = scene::flatten_rounds(shape); why != scene::BlockRefusal::none) return refusal_text(why);
    world().touch(key);
    set_shape(key, std::move(shape));
    world().commit(tr("Make the sides flat"));
    return {};
}

std::string BlockEdit::cut(const ObjectKey& key, const glm::dvec3& normal, const double distance, const CutKeep keep, std::vector<ObjectKey>& made) {
    if (!may_change(key)) return world().why_fixed(key);
    const scene::BlockShape shape = *world().find(key)->get<scene::Block>();
    // The new faces look as the one they are most alike.
    const auto like = [&](const glm::dvec3& way) {
        std::size_t best = 0;
        double nearest = -2.0;
        for (std::size_t i = 0; i < shape.faces.size(); ++i)
            if (const double d = glm::dot(glm::normalize(shape.faces[i].normal), way); d > nearest) nearest = d, best = i;
        return *scene::face_look(shape, best);
    };
    auto first = scene::cut_block(shape, normal, distance, like(normal)), second = scene::cut_block(shape, -normal, -distance, like(-normal));
    if (!first || !second) return tr("The plane does not go through the block");
    auto& w = world();
    w.touch(key);
    set_shape(key, keep == CutKeep::second ? *second : *first);
    made = {key};
    if (keep == CutKeep::both)
        for (const auto& other : put_beside(key, std::span(&*second, 1))) made.push_back(other);
    for (const auto& each : made) settle(each);
    w.commit(tr("Cut a block"));
    for (auto& each : made) each = now(w, each);
    w.choose(made);
    return {};
}

std::string BlockEdit::extrude(const ObjectKey& key, const std::size_t face, const double height, std::vector<ObjectKey>& made) {
    if (!may_change(key)) return world().why_fixed(key);
    const scene::BlockShape shape = *world().find(key)->get<scene::Block>();
    if (scene::face_is_round(shape, face)) return tr("Only a flat face is pulled out");
    const auto more = scene::extrude_face(shape, scene::block_geometry(shape), face, height);
    if (!more) return refusal_text(scene::BlockRefusal::gone);
    auto& w = world();
    w.touch(key);
    made = put_beside(key, std::span(&*more, 1));
    for (const auto& each : made) settle(each);
    w.commit(tr("Pull a block out"));
    for (auto& each : made) each = now(w, each);
    w.choose(made);
    return {};
}

std::string BlockEdit::make_hollow(const ObjectKey& key, const double thickness, const std::span<const std::size_t> open, std::vector<ObjectKey>& made) {
    if (!may_change(key)) return world().why_fixed(key);
    const scene::BlockShape shape = *world().find(key)->get<scene::Block>();
    const auto walls = scene::hollow_block(shape, thickness, open);
    if (walls.empty()) return tr("Walls this thick leave nothing inside");
    auto& w = world();
    w.touch(key);
    made = put_beside(key, std::span(walls).subspan(1));
    made.insert(made.begin(), key);
    set_shape(key, walls.front());
    for (const auto& each : made) settle(each);
    const auto group = walls.size() > 1 ? w.group(made, tr("Hollow block"), false) : std::nullopt;
    w.commit(tr("Make a block hollow"));
    for (auto& each : made) each = now(w, each);
    if (group) {
        const auto whole = now(w, *group);
        if (w.find(whole)) w.choose(std::span(&whole, 1));
    } else {
        w.choose(made);
    }
    return {};
}

// ---- The model ------------------------------------------------------------------

std::string BlockEdit::save_model(const std::span<const ObjectKey> keys, const std::string& name, std::string& file) {
    if (!work_ || !work_->project()) return tr("No project is open.");
    if (keys.empty()) return tr("Nothing is chosen.");
    if (name.empty() || name.find_first_of("/\\:*?\"<>|") != std::string::npos) return tr("A name cannot have / \\ : * ? \" < > |");
    auto& w = world();
    const auto& project = *work_->project();
    // Their place: one block's own axes, several stand as the map does; the
    // middle of the bottom.
    std::vector<RoutePose> poses;
    for (const auto& key : keys) {
        if (!may_change(key)) return w.find(key) ? w.why_fixed(key) : std::string(tr("Nothing is chosen."));
        const auto pose = w.route_pose(key);
        if (!pose) return tr("Open the prefab first: its objects have no place on the route.");
        poses.push_back(*pose);
    }
    RoutePose origin{.tile_x = poses.front().tile_x, .tile_z = poses.front().tile_z, .position = poses.front().position};
    if (keys.size() == 1) origin.rotation = poses.front().rotation;
    const auto turn = glm::normalize(glm::dquat(origin.rotation));
    constexpr double tile = formats::route_tile_size;
    std::vector<project::StandingBlock> blocks;
    glm::dvec3 low{DBL_MAX}, high{-DBL_MAX};
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const auto& pose = poses[i];
        glm::dmat4 at = glm::mat4_cast(glm::conjugate(turn) * glm::normalize(glm::dquat(pose.rotation)));
        for (int k = 0; k < 3; ++k) at[k] *= static_cast<double>(pose.scale[k]);
        const auto place = pose.position + glm::dvec3((pose.tile_x - origin.tile_x) * tile, 0.0, (pose.tile_z - origin.tile_z) * tile) - origin.position;
        at[3] = glm::dvec4(glm::conjugate(turn) * place, 1.0);
        const auto* block = w.find(keys[i])->get<scene::Block>();
        for (const auto& point : scene::block_geometry(*block).points) {
            const auto p = glm::dvec3(at * glm::dvec4(point, 1.0));
            low = glm::min(low, p);
            high = glm::max(high, p);
        }
        blocks.push_back({block, at});
    }
    if (!(low.x <= high.x)) return refusal_text(scene::BlockRefusal::gone);
    const glm::dvec3 middle{(low.x + high.x) * 0.5, low.y, (low.z + high.z) * 0.5};
    for (auto& block : blocks) block.at[3] -= glm::dvec4(middle, 0.0);
    origin.position += turn * middle;
    // The materials: the faces' own, named beside the model.
    const auto look_of = [&](const std::string& material) -> std::optional<formats::MaterialPatch> {
        const auto text = read_text(project.content() / core::utf8_path(material));
        if (!text) return std::nullopt;
        auto parsed = formats::parse_material(*text, material, true);
        return parsed.ok() ? std::optional(std::move(parsed.patch)) : std::nullopt;
    };
    const auto parts = project::joined_blocks(blocks, [&](const std::string& material) {
        const auto patch = look_of(material);
        return patch && patch->alpha_mode && *patch->alpha_mode != formats::AlphaMode::opaque;
    });
    // Its name: the first free one.
    const auto drop = project.drop_folders.find("models");
    const auto folder = (project.root / core::utf8_path(drop != project.drop_folders.end() ? drop->second : "Content/Models")).lexically_normal();
    std::error_code ec;
    auto free = name;
    const auto taken = [&](const std::string& stem) {
        return fs::exists(folder / core::utf8_path(stem + ".glb"), ec) || fs::exists(folder / core::utf8_path(stem + ".glb" + std::string(project::material_file_suffix)), ec);
    };
    for (int i = 2; taken(free) && i < 10000; ++i) free = name + " " + std::to_string(i);
    auto glb = assets::block_model_glb(parts, free, look_of);
    if (glb.empty()) return refusal_text(scene::BlockRefusal::gone);
    file = core::path_text((folder / core::utf8_path(free + ".glb")).lexically_relative(project.content()));
    std::replace(file.begin(), file.end(), '\\', '/');
    const auto slash = file.rfind('/');
    const auto beside = slash == std::string::npos ? std::string() : file.substr(0, slash + 1);
    std::string materials, error;
    for (const auto& part : parts) {
        if (part.material.empty()) continue;
        const auto more = formats::assign_material(materials, {.name = assets::block_material_name(part.material)}, project::rebased_path(part.material, {}, beside), error);
        if (!more) return error;
        materials = *more;
    }
    std::vector<FileToCopy> files{{.from = {}, .to = free + ".glb", .text = std::move(glb)}};
    if (!materials.empty()) files.push_back({.from = {}, .to = free + ".glb" + std::string(project::material_file_suffix), .text = std::move(materials)});
    const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    auto placed = put_files(files, folder, project.root / "Library" / "Undo" / (std::to_string(stamp) + "-b" + std::to_string(++serial_)), error);
    if (!placed) return error;
    const auto kept = std::make_shared<PlacedFiles>(std::move(*placed));
    const auto swap = [this, kept](const bool out) {
        std::string problem;
        if (out ? take_out(*kept, problem) : put_back(*kept, problem)) return;
        refusal_ = problem;
        refused_at_ = ImGui::GetTime();
    };
    w.undo().push({.name = trf("Save the model %s", free.c_str()), .undo = [swap] { swap(true); }, .redo = [swap] { swap(false); }, .bytes = 512});
    work_->build({{project::Root::content, file}});
    waiting_.push_back({.source = file, .at = origin, .blocks = {keys.begin(), keys.end()}, .until = std::chrono::steady_clock::now() + std::chrono::minutes(5)});
    return {};
}

// The model saved stands where its blocks did once the route has it.
void BlockEdit::place_saved() {
    auto& w = world();
    if (waiting_.empty() || !work_ || !work_->project() || w.stepping() || !frame_.bridge || !frame_.bridge->vfs) return;
    auto& next = waiting_.front();
    const auto state = work_->source(next.source);
    const bool settled = !work_->building() && state.known && !state.stale;
    const bool failed = settled && state.state == project::SourceState::State::failed;
    const auto vfs = frame_.bridge->vfs();
    const auto path = core::VirtualPath::parse("ROUTES/" + work_->project()->id + "/" + next.source);
    const bool there = std::all_of(next.blocks.begin(), next.blocks.end(), [&](const ObjectKey& key) { return may_change(key); });
    if (!there || failed || std::chrono::steady_clock::now() > next.until) {
        if (failed) model_error_ = state.words.empty() ? state.message : state.words;
        waiting_.erase(waiting_.begin());
        return;
    }
    if (!settled || !vfs || !path || !assets::exists(*vfs, *path)) return;
    const auto one = std::move(next);
    waiting_.erase(waiting_.begin());
    std::string error;
    const auto slash = one.source.rfind('/');
    auto name = slash == std::string::npos ? one.source : one.source.substr(slash + 1);
    const auto made = w.create_model(one.source, one.at, name, error, false);
    if (!made) {
        model_error_ = error;
        return;
    }
    // The blocks go, and what held nothing but them.
    for (const auto& key : one.blocks) {
        const auto* object = w.find(key);
        const auto* parent = object ? object->parent() : nullptr;
        const std::optional<ObjectKey> above = parent ? std::optional(ObjectKey{key.scene, parent->id()}) : std::nullopt;
        w.drop(key);
        if (const auto* left = above ? w.find(*above) : nullptr; left && left->children().empty() && left->components().size() <= 1) w.drop(*above);
    }
    w.commit(tr("A model instead of blocks"));
    const auto placed = now(w, *made);
    if (w.find(placed)) w.choose(std::span(&placed, 1));
}

// ---- Over the picture -------------------------------------------------------------

std::optional<BlockEdit::Plane> BlockEdit::plane_at(const BlockTools::Surface& on) const {
    Plane out;
    if (!on.block) {
        const auto at = view_.route(on.place);
        out.origin = view_.scene(RoutePose{.tile_x = at.tile_x, .tile_z = at.tile_z});
        // On the grid (a fine one: a block stands on the ground, not over it).
        const double fine = (std::min)(grid_, 0.25);
        out.base = std::floor((at.position.y + 0.001) / fine) * fine;
        return out;
    }
    const auto* object = world().find(*on.block);
    const auto* block = object ? object->get<scene::Block>() : nullptr;
    const auto pose = block ? world().route_pose(*on.block) : std::nullopt;
    if (!pose) return std::nullopt;
    const auto& g = blocks_.geometry(*on.block, *block);
    const auto m = view_.matrix(*pose);
    out.turn = glm::normalize(glm::dquat(pose->rotation));
    const auto n = glm::conjugate(out.turn) * on.normal;
    int axis = -1;
    for (int k = 0; k < 3; ++k)
        if (std::abs(n[k]) > 1.0 - 1e-6) axis = k;
    if (axis >= 0) {
        out.origin = glm::dvec3(m * glm::dvec4(g.low, 1.0));
        out.up = axis;
        out.sign = n[axis] > 0.0 ? 1.0 : -1.0;
    } else {
        // A slope: along it and up it.
        glm::dvec3 right, up;
        scene::face_axes(on.normal, right, up);
        out.turn = glm::normalize(glm::quat_cast(glm::dmat3(right, on.normal, glm::cross(right, on.normal))));
        out.origin = glm::dvec3(m * glm::dvec4(g.points[g.faces[on.part].corners.front()], 1.0));
    }
    out.base = snapped(out.local(on.place)[out.up], 1e-6);
    return out;
}

void BlockEdit::draw_grid(ImDrawList* list, const Plane& plane, const glm::dvec3& at) const {
    // Lines too near one another on the screen: every fifth, tenth...
    double cell = step();
    const double pixel = view_.pixel(plane.scene(at));
    for (const double more : {5.0, 2.0, 5.0, 2.0, 5.0})
        if (cell / pixel < static_cast<double>(look::px(9.0f))) cell *= more;
    const auto k = plane.across();
    constexpr int cells = 8;
    const double x = snapped(at[k[0]], cell), y = snapped(at[k[1]], cell);
    for (int way = 0; way < 2; ++way)
        for (int i = -cells; i <= cells; ++i) {
            auto a = at, b = at;
            const int along = k[way], across = k[1 - way];
            a[across] = b[across] = (way ? x : y) + i * cell;
            const double half = std::sqrt(static_cast<double>(cells * cells - i * i)) * cell;
            a[along] = (way ? y : x) - half;
            b[along] = (way ? y : x) + half;
            view_.line(list, plane.scene(a), plane.scene(b), IM_COL32(255, 255, 255, 30 + 90 * (cells - std::abs(i)) / cells), look::px(1.0f));
        }
    if (const auto spot = view_.point(plane.scene(at))) {
        list->AddCircleFilled(*spot, look::px(4.0f), look::u32(look::colour::accent));
        list->AddCircle(*spot, look::px(4.0f), IM_COL32_WHITE, 0, look::px(1.0f));
    }
}

void BlockEdit::size_label(ImDrawList* list, const glm::dvec3& at, const double metres) const {
    const auto spot = view_.point(at);
    if (!spot) return;
    const auto text = trf("%.2f m", metres);
    const auto room = ImGui::CalcTextSize(text.c_str());
    const float pad = look::px(5.0f);
    const ImVec2 from{spot->x - room.x * 0.5f, spot->y - room.y * 0.5f};
    list->AddRectFilled({from.x - pad, from.y - pad * 0.5f}, {from.x + room.x + pad, from.y + room.y + pad * 0.5f}, look::u32(look::colour::base, 0.88f), look::px(4.0f));
    list->AddText(from, look::u32(look::colour::text), text.c_str());
}

void BlockEdit::draw_box(ImDrawList* list, const Plane& plane, const glm::dvec3& low, const glm::dvec3& high) const {
    const auto colour = look::u32(look::colour::accent);
    const auto corner = [&](const int i) { return plane.scene({i & 1 ? high.x : low.x, i & 2 ? high.y : low.y, i & 4 ? high.z : low.z}); };
    for (int i = 0; i < 8; ++i)
        for (const int bit : {1, 2, 4})
            if (!(i & bit)) view_.line(list, corner(i), corner(i | bit), colour, look::px(2.0f));
    // Its sizes at the edges nearest to the eye.
    const auto size = high - low;
    for (int k = 0; k < 3; ++k) {
        if (size[k] < 1e-6) continue;
        double nearest = DBL_MAX;
        glm::dvec3 at{0.0};
        for (int i = 0; i < 8; ++i) {
            if (i & (1 << k)) continue;
            const auto middle = (corner(i) + corner(i | (1 << k))) * 0.5;
            if (const double far = glm::distance(middle, view_.eye()); far < nearest) nearest = far, at = middle;
        }
        size_label(list, at, size[k]);
    }
}

void BlockEdit::edges_of(ImDrawList* list, const scene::BlockGeometry& geometry, const glm::dmat4& at, const ImU32 colour, const float width) const {
    for (const auto& edge : geometry.edges) {
        if (geometry.faces[edge.left].face == geometry.faces[edge.right].face) continue;
        view_.line(list, glm::dvec3(at * glm::dvec4(geometry.points[edge.a], 1.0)), glm::dvec3(at * glm::dvec4(geometry.points[edge.b], 1.0)), colour, width);
    }
}

void BlockEdit::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered, const ImGuiID picture) {
    if (!world().active() || frame_.tab != Tab::edit || frame_.tool != Tool::block || !frame_.frame || !frame_.frame->edit_camera.valid) return;
    view_ = PictureView(frame_.frame->edit_camera, pos, size);
    if (!view_.valid()) return;
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
    const bool free = hovered && !ImGui::IsMouseDown(ImGuiMouseButton_Right) && !ImGui::IsMouseDown(ImGuiMouseButton_Middle) && !ImGui::GetIO().KeyAlt;
    switch (mode_) {
    case BlockMode::draw: draw_mode(list, free); break;
    case BlockMode::faces: face_mode(list, free); break;
    case BlockMode::edges:
    case BlockMode::corners: point_mode(list, pos, size, free, picture); break;
    case BlockMode::cut: cut_mode(list, free); break;
    }
    list->PopClipRect();
}

void BlockEdit::draw_mode(ImDrawList* list, const bool hovered) {
    const auto mouse = ImGui::GetIO().MousePos;
    if (!draft_) {
        if (!hovered || world().stepping()) return;
        const auto on = blocks_.under(mouse, std::nullopt);
        const auto plane = on ? plane_at(*on) : std::nullopt;
        if (!plane) return;
        const auto at = plane->snap(plane->local(on->place), step());
        draw_grid(list, *plane, at);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            has_mouse_ = true;
            draft_ = std::make_unique<Draft>(Draft{.plane = *plane, .a = at, .b = at});
        }
        return;
    }
    auto& d = *draft_;
    has_mouse_ = true;
    if (!d.rising) {
        if (const auto at = d.plane.meets(view_.ray(mouse))) d.b = d.plane.snap(*at, step());
        draw_grid(list, d.plane, d.b);
        const bool let_go = d.held && !ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const bool clicked = !d.held && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        if (let_go) d.held = false;
        if ((let_go || clicked) && d.wide()) {
            d.rising = true;
            d.height = step();
        }
        const auto [low, high] = d.box();
        draw_box(list, d.plane, low, high);
        return;
    }
    if (const auto t = along_line(d.plane.scene(d.b), d.plane.normal(), view_.ray(mouse))) d.height = std::clamp(snapped(*t, step()), step(), scene::most_block_size);
    const auto [low, high] = d.box();
    draw_box(list, d.plane, low, high);
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) finish_draft();
}

void BlockEdit::finish_draft() {
    const auto d = std::move(draft_);
    if (!d || world().stepping()) return;
    const auto [low, high] = d->box();
    const glm::dvec3 at{(low.x + high.x) * 0.5, low.y, (low.z + high.z) * 0.5};
    auto shape = scene::box_block(high - low);
    // The pictures from the grid's whole metres: they run on from one block
    // to the next.
    shape.anchor = glm::floor(at + 1e-6) - at;
    scene::BlockLook own;
    own.material.path = material_;
    scene::set_look(shape, own);
    auto pose = view_.route(d->plane.scene(at));
    pose.rotation = glm::quat(d->plane.turn);
    // (A tile's metres have no dust in their last digits.)
    for (int k = 0; k < 3; ++k) pose.position[k] = std::round(pose.position[k] * 1e6) / 1e6;
    const World::FigurePart part{.shape = std::move(shape)};
    std::string error;
    auto& w = world();
    const auto made = w.create_figure(std::span(&part, 1), pose, {}, error, false);
    if (!made) {
        refusal_ = error;
        refused_at_ = ImGui::GetTime();
        return;
    }
    w.commit(tr("Draw a block"));
    const auto placed = now(w, *made);
    if (w.find(placed)) w.choose(std::span(&placed, 1));
}

void BlockEdit::face_mode(ImDrawList* list, const bool hovered) {
    const auto& io = ImGui::GetIO();
    auto& w = world();
    if (!pulled_) {
        if (!hovered || w.stepping()) return;
        const auto on = blocks_.under(io.MousePos, std::nullopt);
        const bool clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        if (!on || !on->block) {
            if (clicked) w.choose_none();
            return;
        }
        const auto key = *on->block;
        if (!may_change(key)) {
            if (clicked) refusal_ = w.why_fixed(key), refused_at_ = ImGui::GetTime();
            return;
        }
        blocks_.draw_face(list, key, on->face, look::u32(look::colour::accent_hovered));
        if (!clicked) return;
        has_mouse_ = true;
        const auto* block = w.find(key)->get<scene::Block>();
        pulled_ = std::make_unique<Pull>(Pull{.key = key,
                                              .face = on->face,
                                              .out = io.KeyShift,
                                              .start = *block,
                                              .geometry = blocks_.geometry(key, *block),
                                              .at = view_.matrix(*w.route_pose(key)),
                                              .place = on->place,
                                              .normal = on->normal});
        if (pulled_->out && scene::face_is_round(pulled_->start, on->face)) {
            refusal_ = tr("Only a flat face is pulled out");
            refused_at_ = ImGui::GetTime();
            pulled_.reset();
        }
        return;
    }
    auto& p = *pulled_;
    has_mouse_ = true;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        auto key = p.made.value_or(p.key);
        const auto face = p.out ? std::size_t{0} : p.face;
        const bool changed = p.by != 0.0, out = p.out;
        pulled_.reset();
        if (!changed && w.stepping()) w.cancel(); // brought back where it was
        if (changed) {
            settle(key);
            if (out) w.commit(tr("Pull a block out"));
            else w.commit(tr("Move a face"));
            key = now(w, key);
        }
        if (w.find(key)) {
            const bool same = !changed && w.choice().size() == 1 && w.choice().front() == key && blocks_.chosen_face(key) == face;
            w.choose(std::span(&key, 1));
            blocks_.choose_face(key, same ? std::nullopt : std::optional(face));
        }
        return;
    }
    if (const auto t = along_line(p.place, p.normal, view_.ray(io.MousePos))) {
        double by = snapped(*t, step());
        if (p.out) by = (std::max)(by, 0.0);
        if (std::abs(by) < 1e-9) by = 0.0;
        if (by != p.by) {
            if (p.out && by == 0.0) {
                w.cancel(); // none again
                p.made.reset();
                p.by = 0.0;
            } else if (p.out) {
                if (const auto more = scene::extrude_face(p.start, p.geometry, p.face, p.own(by))) {
                    if (!p.made) {
                        w.touch(p.key);
                        if (const auto made = put_beside(p.key, std::span(&*more, 1)); !made.empty()) p.made = made.front();
                    } else {
                        set_shape(*p.made, *more);
                    }
                    p.by = by;
                    refusal_.clear();
                } else {
                    refuse(scene::BlockRefusal::gone);
                }
            } else {
                auto shape = p.start;
                const auto why = by == 0.0 ? scene::BlockRefusal::none : scene::move_face(shape, p.face, p.own(by));
                if (why == scene::BlockRefusal::none) {
                    w.touch(p.key);
                    set_shape(p.key, std::move(shape));
                    p.by = by;
                    refusal_.clear();
                } else {
                    refuse(why);
                }
            }
        }
    }
    if (p.out && p.made) blocks_.draw_face(list, *p.made, 0, look::u32(look::colour::accent));
    else blocks_.draw_face(list, p.key, p.face, look::u32(look::colour::accent));
    if (p.by != 0.0) size_label(list, p.place + p.normal * p.by, p.by);
}

void BlockEdit::point_mode(ImDrawList* list, const ImVec2 pos, const ImVec2 size, const bool hovered, const ImGuiID picture) {
    const auto& io = ImGui::GetIO();
    auto& w = world();
    const bool edges = mode_ == BlockMode::edges;
    // (Something else changed the block: an undo, its size.)
    if (points_ && !shifted_) {
        const auto& g = blocks_.geometry(points_->first, *w.find(points_->first)->get<scene::Block>());
        for (const auto& held : points_->second)
            if (std::none_of(g.points.begin(), g.points.end(), [&](const auto& point) { return glm::distance(held, point) < same_place; })) {
                points_.reset();
                break;
            }
    }
    // The arrows at those held.
    if (points_) {
        const auto key = points_->first;
        const auto pose = w.route_pose(key);
        if (!pose) {
            points_.reset();
            return;
        }
        const auto at = shifted_ ? shifted_->at : view_.matrix(*pose);
        glm::dvec3 middle{0.0};
        for (const auto& point : points_->second) middle += point / static_cast<double>(points_->second.size());
        glm::mat4 place = glm::mat4_cast(glm::normalize(pose->rotation));
        place[3] = glm::vec4(glm::vec3(glm::dvec3(at * glm::dvec4(middle, 1.0))), 1.0f);
        const auto& camera = frame_.frame->edit_camera;
        const glm::mat4 projection = glm::perspective(camera.fov, camera.aspect, 0.05f, 10000.0f), view = camera.view;
        ImGuizmo::SetOrthographic(false);
        ImGuizmo::SetDrawlist();
        ImGuizmo::SetRect(pos.x, pos.y, size.x, size.y);
        ImGuizmo::PushID(0x0b10c5);
        const bool was_using = shifted_ != nullptr;
        const bool views = io.KeyAlt || ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsMouseDown(ImGuiMouseButton_Middle);
        {
            const PictureAside aside(views ? 0 : picture);
            ImGuizmo::SetAlternativeWindow(was_using ? ImGui::GetCurrentContext()->HoveredWindow : nullptr);
            ImGuizmo::Manipulate(&view[0][0], &projection[0][0], ImGuizmo::TRANSLATE, ImGuizmo::LOCAL, &place[0][0]);
            ImGuizmo::SetAlternativeWindow(nullptr);
        }
        if (ImGuizmo::IsUsing() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            ImGuizmo::Enable(false);
            ImGuizmo::Enable(true);
        }
        const bool using_now = ImGuizmo::IsUsing();
        gizmo_over_ = using_now || (!views && ImGuizmo::IsOver(ImGuizmo::TRANSLATE));
        ImGuizmo::PopID();
        if (!using_now) {
            gizmo_dropped_ = false;
            if (shifted_) {
                const bool changed = shifted_->by != glm::dvec3{0.0};
                shifted_.reset();
                if (!changed && w.stepping()) w.cancel();
                if (changed) {
                    const auto moved = settle(key);
                    for (auto& point : points_->second) point -= moved;
                    w.commit(tr("Move corners"));
                    points_->first = now(w, key);
                    if (!w.find(points_->first)) points_.reset();
                }
            }
        } else if (!gizmo_dropped_) {
            if (!shifted_ && !w.stepping()) {
                const auto* block = w.find(key)->get<scene::Block>();
                shifted_ = std::make_unique<Shift>(Shift{.key = key, .start = *block, .geometry = scene::block_geometry(*block), .at = at, .points = points_->second, .middle = middle});
            }
            if (shifted_) {
                auto& s = *shifted_;
                auto by = glm::inverse(glm::dmat3(s.at)) * (glm::dvec3(place[3]) - glm::dvec3(s.at * glm::dvec4(s.middle, 1.0)));
                for (int k = 0; k < 3; ++k) by[k] = std::abs(by[k]) < 1e-5 ? 0.0 : snapped(by[k], step());
                if (by != s.by) {
                    auto points = s.geometry.points;
                    for (auto& point : points)
                        if (std::any_of(s.points.begin(), s.points.end(), [&](const auto& held) { return glm::distance(held, point) < same_place; })) point += by;
                    auto shape = s.start;
                    const auto why = by == glm::dvec3{0.0} ? scene::BlockRefusal::none : scene::move_corners(shape, s.geometry, points);
                    if (why == scene::BlockRefusal::none) {
                        w.touch(key);
                        set_shape(key, std::move(shape));
                        s.by = by;
                        points_->second = s.points;
                        for (auto& point : points_->second) point += by;
                        refusal_.clear();
                    } else {
                        refuse(why);
                    }
                }
            }
        }
        has_mouse_ = has_mouse_ || gizmo_over_ || shifted_;
    }
    // The corners (the edges) of the chosen block and of the one under the mouse.
    std::vector<ObjectKey> those;
    if (const auto own = chosen()) those.push_back(*own);
    std::optional<ObjectKey> body;
    if (hovered && !gizmo_over_ && !shifted_)
        if (const auto on = blocks_.under(io.MousePos, std::nullopt); on && on->block && may_change(*on->block)) {
            body = on->block;
            if (those.empty() || those.front() != *body) those.push_back(*body);
        }
    struct Near {
        ObjectKey key;
        std::vector<glm::dvec3> points;
        float away = 0.0f;
        double far = 0.0;
    };
    std::optional<Near> over;
    const auto colour = look::u32(look::colour::accent), dim = look::u32(look::colour::text, 0.85f), lit = look::u32(look::colour::warn);
    const auto held = [&](const ObjectKey& key, const glm::dvec3& point) {
        return points_ && points_->first == key && std::any_of(points_->second.begin(), points_->second.end(), [&](const auto& p) { return glm::distance(p, point) < same_place; });
    };
    for (const auto& key : those) {
        const auto* block = w.find(key)->get<scene::Block>();
        const auto pose = w.route_pose(key);
        if (!pose) continue;
        const auto& g = blocks_.geometry(key, *block);
        const auto m = view_.matrix(*pose);
        edges_of(list, g, m, key == those.front() ? colour : dim, look::px(1.5f));
        if (!block->rounds.empty()) continue;
        // Those on a side turned to the eye.
        std::vector<char> seen(g.points.size(), 0);
        const auto normals = glm::transpose(glm::inverse(glm::dmat3(m)));
        const auto place = [&](const std::uint32_t i) { return glm::dvec3(m * glm::dvec4(g.points[i], 1.0)); };
        for (const auto& face : g.faces)
            if (glm::dot(normals * face.normal, place(face.corners.front()) - view_.eye()) < 0.0)
                for (const auto i : face.corners) seen[i] = 1;
        const auto offer = [&](std::vector<glm::dvec3> points, const float away, const glm::dvec3& where) {
            const double far = glm::distance(where, view_.eye());
            if (!over || away < over->away - look::px(3.0f) || (away < over->away + look::px(3.0f) && far < over->far)) over = Near{key, std::move(points), away, far};
        };
        const bool look_for = hovered && !gizmo_over_ && !shifted_;
        if (edges) {
            for (const auto& edge : g.edges) {
                if (!seen[edge.a] || !seen[edge.b]) continue;
                const auto a = view_.point(place(edge.a)), b = view_.point(place(edge.b));
                if (!a || !b) continue;
                if (held(key, g.points[edge.a]) && held(key, g.points[edge.b])) list->AddLine(*a, *b, lit, look::px(4.0f));
                if (const float away = to_segment(io.MousePos, *a, *b); look_for && away < look::px(edge_reach)) offer({g.points[edge.a], g.points[edge.b]}, away, (place(edge.a) + place(edge.b)) * 0.5);
            }
        } else {
            for (std::uint32_t i = 0; i < g.points.size(); ++i) {
                const auto spot = view_.point(place(i));
                if (!spot) continue;
                const bool on = held(key, g.points[i]);
                const float half = look::px(on ? 5.0f : 4.0f);
                list->AddRectFilled({spot->x - half, spot->y - half}, {spot->x + half, spot->y + half}, on ? lit : seen[i] ? IM_COL32_WHITE : IM_COL32(255, 255, 255, 90));
                list->AddRect({spot->x - half, spot->y - half}, {spot->x + half, spot->y + half}, IM_COL32(0, 0, 0, 160));
                if (const float away = std::hypot(spot->x - io.MousePos.x, spot->y - io.MousePos.y); look_for && seen[i] && away < look::px(corner_reach)) offer({g.points[i]}, away, place(i));
            }
        }
    }
    if (over) {
        const auto pose = w.route_pose(over->key);
        const auto m = view_.matrix(*pose);
        const auto a = view_.point(glm::dvec3(m * glm::dvec4(over->points.front(), 1.0))), b = view_.point(glm::dvec3(m * glm::dvec4(over->points.back(), 1.0)));
        if (a && b && over->points.size() > 1) list->AddLine(*a, *b, lit, look::px(4.0f));
        else if (a) list->AddCircle(*a, look::px(8.0f), lit, 0, look::px(2.0f));
    }
    if (!hovered || gizmo_over_ || shifted_ || w.stepping() || !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return;
    has_mouse_ = true;
    if (over) {
        if (io.KeyShift && points_ && points_->first == over->key) {
            // Added; those held already let go.
            const bool all = std::all_of(over->points.begin(), over->points.end(), [&](const auto& p) { return held(over->key, p); });
            for (const auto& p : over->points) {
                if (all) std::erase_if(points_->second, [&](const auto& had) { return glm::distance(had, p) < same_place; });
                else if (!held(over->key, p)) points_->second.push_back(p);
            }
            if (points_->second.empty()) points_.reset();
        } else {
            points_ = {over->key, over->points};
        }
        const auto key = over->key;
        if (w.choice().size() != 1 || w.choice().front() != key) w.choose(std::span(&key, 1));
        return;
    }
    points_.reset();
    if (body) {
        w.choose(std::span(&*body, 1));
        if (!w.find(*body)->get<scene::Block>()->rounds.empty()) refuse(scene::BlockRefusal::round);
    } else {
        w.choose_none();
    }
}

void BlockEdit::cut_mode(ImDrawList* list, const bool hovered) {
    const auto mouse = ImGui::GetIO().MousePos;
    auto& w = world();
    if (!cut_) {
        if (!hovered || w.stepping()) return;
        const auto on = blocks_.under(mouse, std::nullopt);
        const bool clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        if (!on || !on->block) {
            if (clicked) w.choose_none();
            return;
        }
        const auto key = *on->block;
        if (!may_change(key)) {
            if (clicked) refusal_ = w.why_fixed(key), refused_at_ = ImGui::GetTime();
            return;
        }
        const auto plane = plane_at(*on);
        if (!plane) return;
        const auto at = plane->snap(plane->local(on->place), step());
        blocks_.draw_face(list, key, on->face, look::u32(look::colour::accent_hovered));
        draw_grid(list, *plane, at);
        if (!clicked) return;
        has_mouse_ = true;
        cut_ = std::make_unique<Cut>(Cut{.key = key, .face = on->face, .plane = *plane, .a = at, .b = at});
        w.choose(std::span(&key, 1));
        return;
    }
    auto& c = *cut_;
    has_mouse_ = true;
    if (const auto at = c.plane.meets(view_.ray(mouse))) c.b = c.plane.snap(*at, step());
    draw_grid(list, c.plane, c.b);
    view_.line(list, c.plane.scene(c.a), c.plane.scene(c.b), look::u32(look::colour::warn), look::px(2.0f));
    const bool let_go = c.held && !ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const bool clicked = !c.held && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (let_go) c.held = false;
    if (!c.long_enough()) return;
    const auto m = view_.matrix(*w.route_pose(c.key));
    const auto [normal, distance] = c.through(m);
    const scene::BlockShape& shape = *w.find(c.key)->get<scene::Block>();
    // The parts as they would be, the one that goes in red.
    const auto part = [&](const glm::dvec3& way, const double far, const bool stays) {
        if (const auto half = scene::cut_block(shape, way, far, {}))
            edges_of(list, scene::block_geometry(*half), m, look::u32(stays ? look::colour::accent : look::colour::bad), look::px(2.0f));
    };
    if (keep_ != CutKeep::second) part(-normal, -distance, keep_ == CutKeep::both);
    part(normal, distance, keep_ != CutKeep::second);
    if (keep_ == CutKeep::second) part(-normal, -distance, true);
    if (!let_go && !clicked) return;
    const auto key = c.key;
    cut_.reset();
    std::vector<ObjectKey> made;
    refusal_ = cut(key, normal, distance, keep_, made);
    refused_at_ = ImGui::GetTime();
}

// ---- The window -----------------------------------------------------------------

void BlockEdit::draw_window() {
    const bool tool_on = frame_.tool == Tool::block;
    const bool taken = tool_on && last_tool_ != Tool::block;
    if (!tool_on && last_tool_ == Tool::block) window_open_ = false; // its tab goes with the tool
    last_tool_ = frame_.tool;
    if (taken) window_open_ = true;
    if (!window_open_) return;
    ui::dockable_next_window();
    ImGui::SetNextWindowSize({380.0f, 620.0f}, ImGuiCond_FirstUseEver);
    if (taken) ImGui::SetNextWindowFocus();
    const std::string title = std::string(tr("Block")) + "###editor_block";
    if (!ImGui::Begin(title.c_str(), &window_open_)) {
        ImGui::End();
        return;
    }
    auto& w = world();
    if (!w.active()) {
        ui::wrapped_hint(tr("The map is filled on the open project's built route (the Edit tab)."));
        ImGui::End();
        return;
    }
    const char* modes[] = {tr("Draw##block"), tr("Faces"), tr("Edges"), tr("Corners"), tr("Cut##block")};
    int mode = static_cast<int>(mode_);
    if (fill_ui::choice_buttons(modes, 5, mode)) set_mode(static_cast<BlockMode>(mode));
    ImGui::Spacing();
    ui::wrapped_text(tr("Grid, m"));
    ImGui::SameLine();
    look::key_cap("[");
    ImGui::SameLine();
    look::key_cap("]");
    for (std::size_t i = 0; i < block_grids.size(); ++i) {
        const auto label = metres_text(block_grids[i]) + "##grid" + std::to_string(i);
        if (i > 0) ui::same_line_for(label.c_str());
        if (look::button(look::Icon::none, label.c_str(), {.selected = grid_ == block_grids[i]})) grid_ = block_grids[i];
    }
    if (mode_ == BlockMode::draw) {
        ImGui::Spacing();
        ui::wrapped_text(tr("New blocks' material"));
        (void)materials_.field("##new_block_material", material_, true);
    }
    if (mode_ == BlockMode::cut) {
        ImGui::Spacing();
        ui::wrapped_text(tr("What stays"));
        const char* parts[] = {tr("Both parts"), tr("The first"), tr("The second")};
        int keep = static_cast<int>(keep_);
        if (fill_ui::choice_buttons(parts, 3, keep)) keep_ = static_cast<CutKeep>(keep);
    }
    const auto those = chosen_blocks();
    std::string step;
    if (const auto one = chosen()) {
        block_ui(*one);
        if (w.find(*one) && look::begin_card("##block_figure", tr("Figure"), look::Icon::cube)) {
            const auto key = *one;
            step = blocks_.inspector(std::span(&key, 1), false);
            look::end_card();
        }
    }
    if (!those.empty()) model_ui(those);
    objects_.name_step(std::move(step));
    objects_.end_fields();
    ImGui::End();
}

void BlockEdit::block_ui(const ObjectKey& key) {
    const auto shape = static_cast<const scene::BlockShape&>(*world().find(key)->get<scene::Block>());
    if (!look::begin_card("##block_work", tr("Block"), look::Icon::block)) return;
    const auto said = [&](std::string why) {
        refusal_ = std::move(why);
        refused_at_ = ImGui::GetTime();
    };
    std::vector<ObjectKey> made;
    const auto face = blocks_.chosen_face(key);
    const auto metres = [](const char* id, double& value) {
        ImGui::SetNextItemWidth(look::px(110.0f));
        auto shown = static_cast<float>(value);
        if (ImGui::DragFloat(id, &shown, 0.01f, 0.01f, 100.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) value = std::round(static_cast<double>(shown) * 1000.0) / 1000.0;
    };
    if (face && !scene::face_is_round(shape, *face)) {
        ui::wrapped_text(trf("Pull out %s, m", face_name(shape, *face).c_str()).c_str());
        metres("##pull", pull_);
        ui::same_line_for(tr("Pull out"));
        if (look::button(look::Icon::none, tr("Pull out"))) said(extrude(key, *face, pull_, made));
    }
    ui::wrapped_text(tr("Walls, m"));
    metres("##wall", wall_);
    ui::same_line_for(tr("Make hollow"));
    if (look::button(look::Icon::none, tr("Make hollow"))) {
        const std::vector<std::size_t> open = face ? std::vector{*face} : std::vector<std::size_t>{};
        said(make_hollow(key, wall_, open, made));
    }
    if (face) look::hint(trf("No wall at %s", face_name(shape, *face).c_str()).c_str());
    if (world().find(key) && !shape.rounds.empty() && look::button(look::Icon::none, tr("Make the sides flat"))) said(make_flat(key));
    look::end_card();
}

void BlockEdit::model_ui(const std::span<const ObjectKey> blocks) {
    if (!look::begin_card("##block_model", tr("Save as a model"), look::Icon::package)) return;
    char name[128];
    std::snprintf(name, sizeof name, "%s", model_name_.c_str());
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextWithHint("##model_name", tr("The model's name"), name, sizeof name)) model_name_ = name;
    if (look::button(look::Icon::save, trf("Save the blocks: %zu", blocks.size()).c_str(), {.enabled = !model_name_.empty() && waiting_.empty()})) {
        std::string file;
        model_error_ = save_model(blocks, model_name_, file);
        if (model_error_.empty()) model_name_.clear();
    }
    if (!waiting_.empty()) look::hint(tr("The model is being built, then it takes their place"));
    if (!model_error_.empty()) look::note(look::Icon::error, model_error_.c_str(), look::Tone::bad);
    look::end_card();
}

// ---- Settings, MCP ----------------------------------------------------------------

namespace {

constexpr const char* mode_ids[] = {"draw", "faces", "edges", "corners", "cut"};
constexpr const char* keep_ids[] = {"both", "first", "second"};

[[nodiscard]] double number_of(const json5::Value* value, const double otherwise) { return value && value->is_number() ? value->number : otherwise; }
[[nodiscard]] std::string text_of(const json5::Value* value) { return value && value->is_string() ? value->string : std::string(); }
[[nodiscard]] std::optional<glm::dvec3> place_of(const json5::Value* value) {
    if (!value || !value->is_array() || value->items.size() != 3) return std::nullopt;
    glm::dvec3 out{0.0};
    for (int k = 0; k < 3; ++k) {
        if (!value->items[static_cast<std::size_t>(k)].is_number()) return std::nullopt;
        out[k] = value->items[static_cast<std::size_t>(k)].number;
    }
    return out;
}

} // namespace

void BlockEdit::set_mode(const std::string_view id) {
    for (std::size_t i = 0; i < std::size(mode_ids); ++i)
        if (id == mode_ids[i]) set_mode(static_cast<BlockMode>(i));
}

json5::Value BlockEdit::settings_json() const {
    return mcp::object_value({{"mode", mcp::string_value(mode_ids[static_cast<int>(mode_)])}, {"grid", mcp::number_value(grid_)}, {"wall", mcp::number_value(wall_)}});
}

void BlockEdit::load_settings(const json5::Value& value) {
    if (!value.is_object()) return;
    const auto mode = text_of(value.find("mode"));
    for (std::size_t i = 0; i < std::size(mode_ids); ++i)
        if (mode == mode_ids[i]) mode_ = static_cast<BlockMode>(i);
    set_grid(number_of(value.find("grid"), grid_));
    wall_ = std::clamp(number_of(value.find("wall"), wall_), 0.01, 100.0);
}

void BlockEdit::add_tools(mcp::Endpoint& endpoint) {
    using mcp::enum_schema;
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto numbers = [](const char* words) {
        return mcp::object_value({{"type", mcp::string_value("array")},
                                  {"items", mcp::object_value({{"type", mcp::string_value("number")}})},
                                  {"minItems", mcp::number_value(3)},
                                  {"maxItems", mcp::number_value(3)},
                                  {"description", mcp::string_value(words)}});
    };
    const auto list = [](json5::Value items, const char* words) {
        return mcp::object_value({{"type", mcp::string_value("array")}, {"items", std::move(items)}, {"description", mcp::string_value(words)}});
    };
    const auto any_face = [](const char* words) { return mcp::object_value({{"description", mcp::string_value(words)}}); };
    endpoint.add_tool({
        .name = "block_edit",
        .title = "Change a block",
        .description = "The Block tool's works (docs/editor.md, \"Blocks\") on a figure, by its key from figures_list; metres and places in the block's own "
                       "axes (x across, y up, z along, from the middle of its bottom). action: corners (nothing changes: its corners are told); move_face "
                       "(face, by: metres out of the block); move_corners (corners: [{at, by}], the others stay); make_flat (a round side's chords "
                       "become faces); cut (normal, distance: the plane normal * p = distance; keep both, first: normal * p below it, second); extrude (face, "
                       "by: a new block on it); hollow (thickness; open: faces without a wall); save_model (name; keys: several figures, or this one: "
                       "Models/<name>.glb, it takes their place once built). A block stays convex: what would bend it is refused. One step of the undo.",
        .input_schema = object_schema({{"tile_x", typed_schema("integer", "The tile scene's X.")},
                                       {"tile_z", typed_schema("integer", "The tile scene's Z.")},
                                       {"prefab", typed_schema("string", "A prefab's own figure: the prefab's file.")},
                                       {"id", typed_schema("integer", "The object's id in its scene.")},
                                       {"keys", list(typed_schema("object", "A key."), "Of several figures (save_model).")},
                                       {"action", enum_schema({"corners", "move_face", "move_corners", "make_flat", "cut", "extrude", "hollow", "save_model"}, "What to do.")},
                                       {"face", any_face("top, bottom, left, right, front, back, or a number.")},
                                       {"by", typed_schema("number", "Metres.")},
                                       {"corners", list(object_schema({{"at", numbers("Where the corner is.")}, {"by", numbers("How far it goes.")}}, {"at", "by"}), "The corners moved.")},
                                       {"normal", numbers("The cutting plane's.")},
                                       {"distance", typed_schema("number", "The cutting plane's, metres along its normal.")},
                                       {"keep", enum_schema({"both", "first", "second"}, "What stays of a cut (both).")},
                                       {"thickness", typed_schema("number", "The walls', metres.")},
                                       {"open", list(any_face("A face."), "Faces with no wall.")},
                                       {"name", typed_schema("string", "The model's.")}},
                                      {"action"}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                reply(objects_.in_step([&] {
                    auto& w = world();
                    const auto action = text_of(args.find("action"));
                    std::string error;
                    std::vector<ObjectKey> those;
                    if (const auto* several = args.find("keys"); several && several->is_array())
                        for (const auto& one : several->items)
                            if (const auto key = objects_.key_of(one)) those.push_back(*key);
                    if (those.empty())
                        if (const auto key = objects_.key_of(args)) those.push_back(*key);
                    for (const auto& key : those)
                        if (const auto* object = w.find(key); !object || !object->get<scene::Block>()) return mcp::text_result("not a figure: its key as figures_list gives it is needed", true);
                    if (those.empty()) return mcp::text_result("not a figure: its key as figures_list gives it is needed", true);
                    const auto key = those.front();
                    const scene::BlockShape shape = *w.find(key)->get<scene::Block>();
                    if (action == "save_model") {
                        std::string file;
                        error = save_model(those, text_of(args.find("name")), file);
                        if (!error.empty()) return mcp::text_result("not saved: " + error, true);
                        return mcp::text_result(json5::write(mcp::object_value({{"file", mcp::string_value(file)}}), {.strict = true}));
                    }
                    std::optional<std::size_t> face;
                    if (const auto* named = args.find("face"); named && !named->is_null()) {
                        face = BlockTools::face_named(shape, *named, error);
                        if (!face) return mcp::text_result(error, true);
                    }
                    if ((action == "move_face" || action == "extrude") && !face) return mcp::text_result("face is needed", true);
                    const double by = number_of(args.find("by"), 0.0);
                    std::vector<ObjectKey> made{key};
                    if (action == "move_face") {
                        error = move_face(key, *face, by);
                    } else if (action == "move_corners") {
                        auto points = scene::block_geometry(shape).points;
                        const auto* corners = args.find("corners");
                        if (!corners || !corners->is_array() || corners->items.empty()) return mcp::text_result("corners is needed", true);
                        const auto were = points;
                        for (const auto& corner : corners->items) {
                            const auto at = place_of(corner.find("at")), far = place_of(corner.find("by"));
                            if (!at || !far) return mcp::text_result("corners: at and by, three numbers each", true);
                            std::size_t nearest = 0;
                            for (std::size_t i = 1; i < were.size(); ++i)
                                if (glm::distance(were[i], *at) < glm::distance(were[nearest], *at)) nearest = i;
                            if (were.empty() || glm::distance(were[nearest], *at) > 0.01) return mcp::text_result("no corner there (action corners tells them)", true);
                            points[nearest] = were[nearest] + *far;
                        }
                        error = move_corners(key, points);
                    } else if (action == "make_flat") {
                        error = make_flat(key);
                    } else if (action == "cut") {
                        const auto normal = place_of(args.find("normal"));
                        if (!normal || !(glm::length(*normal) > 1e-6)) return mcp::text_result("normal is needed: three numbers", true);
                        auto keep = CutKeep::both;
                        for (std::size_t i = 0; i < std::size(keep_ids); ++i)
                            if (text_of(args.find("keep")) == keep_ids[i]) keep = static_cast<CutKeep>(i);
                        error = cut(key, glm::normalize(*normal), number_of(args.find("distance"), 0.0) / glm::length(*normal), keep, made);
                    } else if (action == "extrude") {
                        error = extrude(key, *face, by, made);
                    } else if (action == "hollow") {
                        std::vector<std::size_t> open;
                        if (const auto* those_open = args.find("open"); those_open && those_open->is_array())
                            for (const auto& one : those_open->items) {
                                const auto found = BlockTools::face_named(shape, one, error);
                                if (!found) return mcp::text_result(error, true);
                                open.push_back(*found);
                            }
                        error = make_hollow(key, number_of(args.find("thickness"), 0.2), open, made);
                    } else if (action != "corners") {
                        return mcp::text_result("no such action", true);
                    }
                    if (!error.empty()) return mcp::text_result("not changed: " + error, true);
                    std::vector<json5::Value> out;
                    for (const auto& each : made)
                        if (w.find(each)) out.push_back(blocks_.describe(each, true));
                    return mcp::text_result(json5::write(mcp::object_value({{"figures", mcp::array_value(std::move(out))}}), {.strict = true}));
                }));
            },
    });
}

} // namespace openrts::editor
