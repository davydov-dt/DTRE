// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "block_tools.hpp"

#include "material_library.hpp"
#include "material_window.hpp"
#include "objects.hpp"

#include <openrts/assets/world_scene.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <utility>

namespace openrts::editor {

using ui::tr;
using ui::trf;
namespace json5 = core::json5;
namespace look = ui::look;

namespace {

constexpr double least_size = 0.01; // m: what a side is dragged down to
constexpr float handle_reach = 9.0f, handle_out = 18.0f; // px at 100 %

[[nodiscard]] double snapped(const double value, const double step) { return step > 0.0 ? std::round(value / step) * step : value; }

// The object's axes' colours, as the gizmo's.
[[nodiscard]] ImVec4 axis_colour(const int axis) { return axis == 0 ? look::colour::axis_x : axis == 1 ? look::colour::axis_y : look::colour::axis_z; }

[[nodiscard]] bool same_block(const scene::BlockShape& a, const scene::BlockShape& b) {
    if (a.faces.size() != b.faces.size() || a.rounds.size() != b.rounds.size() || a.anchor != b.anchor) return false;
    for (std::size_t i = 0; i < a.faces.size(); ++i)
        if (a.faces[i].normal != b.faces[i].normal || a.faces[i].distance != b.faces[i].distance || !a.faces[i].same_look(b.faces[i])) return false;
    for (std::size_t i = 0; i < a.rounds.size(); ++i) {
        const auto &x = a.rounds[i], &y = b.rounds[i];
        if (x.centre != y.centre || x.radius != y.radius || x.sides != y.sides || x.smooth != y.smooth || !x.same_look(y)) return false;
    }
    return true;
}

// A label without its id ("Top##face").
[[nodiscard]] std::string plain(const char* label) { return {label, ImGui::FindRenderedTextEnd(label)}; }

constexpr const char* figure_ids[] = {"cube", "plane", "wedge", "cylinder", "sphere", "stairs"};

} // namespace

std::string figure_name(const FigureKind kind) {
    switch (kind) {
    case FigureKind::box: return tr("Cube");
    case FigureKind::plane: return tr("Plane");
    case FigureKind::wedge: return tr("Wedge");
    case FigureKind::cylinder: return tr("Cylinder");
    case FigureKind::ball: return tr("Sphere");
    case FigureKind::stairs: return tr("Stairs");
    }
    return {};
}

std::vector<World::FigurePart> figure_parts(const FigureKind kind, const std::optional<glm::dvec3>& size, const std::uint32_t sides) {
    const auto one = [&](const scene::Figure figure, const glm::dvec3& own) {
        return std::vector<World::FigurePart>{{.shape = scene::figure_block(figure, size.value_or(own), sides)}};
    };
    switch (kind) {
    case FigureKind::box: return one(scene::Figure::box, {2.0, 2.0, 2.0});
    case FigureKind::plane: return one(scene::Figure::plane, {4.0, scene::plane_thickness, 4.0});
    case FigureKind::wedge: return one(scene::Figure::wedge, {2.0, 2.0, 3.0});
    case FigureKind::cylinder: return one(scene::Figure::cylinder, {2.0, 3.0, 2.0});
    case FigureKind::ball: return one(scene::Figure::ball, {2.0, 2.0, 2.0});
    case FigureKind::stairs: break;
    }
    // Steps of about 15 cm, each a block down to the ground: up towards +z.
    const auto whole = size.value_or(glm::dvec3{1.5, 1.5, 3.0});
    const int count = std::clamp(static_cast<int>(std::lround(whole.y / 0.15)), 1, 64);
    std::vector<World::FigurePart> out;
    const double rise = whole.y / count, tread = whole.z / count;
    for (int i = 0; i < count; ++i)
        out.push_back({.place = {0.0, 0.0, (i + 0.5) * tread - whole.z * 0.5}, .shape = scene::box_block({whole.x, rise * (i + 1), tread})});
    return out;
}

std::string face_name(const scene::BlockShape& block, const std::size_t face) {
    if (scene::face_is_round(block, face)) return tr("Round side");
    if (face >= block.faces.size()) return {};
    const auto& n = block.faces[face].normal;
    constexpr double along = 1.0 - 1e-7;
    if (n.y > along) return plain(tr("Top##face"));
    if (n.y < -along) return plain(tr("Bottom##face"));
    if (n.x > along) return plain(tr("Right##face"));
    if (n.x < -along) return plain(tr("Left##face"));
    if (n.z > along) return plain(tr("Back##face"));
    if (n.z < -along) return plain(tr("Front##face"));
    if (block.faces.size() == 5 && block.rounds.empty() && std::abs(n.x) < 1e-7 && n.y > 0.0) return plain(tr("Slope##face"));
    return trf("Face %zu", face + 1);
}

glm::dvec3 stretch_block(scene::BlockShape& block, const int axis, const bool high, const double size, const bool with_origin) {
    const auto g = scene::block_geometry(block);
    const double now = g.size()[axis];
    if (!g.ok() || !(now > 0.0) || !(size > 0.0)) return glm::dvec3{0.0};
    glm::dvec3 factor{1.0}, about{0.0};
    factor[axis] = size / now;
    about[axis] = high ? g.low[axis] : g.high[axis];
    scene::scale_block(block, about, factor, false);
    if (!with_origin) return glm::dvec3{0.0};
    glm::dvec3 moved{0.0};
    moved[axis] = about[axis] * (1.0 - factor[axis]); // where the origin's place went
    scene::move_block(block, -moved);
    return moved;
}

// A side held by its handle: the figure as it was, where it stood.
struct BlockTools::Drag {
    ObjectKey key;
    int axis = 0;
    bool high = true;
    scene::BlockShape start;
    RoutePose pose;
    glm::dmat4 at{1.0};
    glm::dvec3 low{0.0}, high_corner{0.0};
    double grabbed = 0.0; // along the axis from the side, where the mouse took it
    double size = 0.0;
    bool with_origin = true;
};

BlockTools::BlockTools(ObjectsEditor& objects, MaterialWindow& materials) : objects_(objects), materials_(materials) {}
BlockTools::~BlockTools() = default;

World& BlockTools::world() const { return objects_.world(); }

const scene::Block* BlockTools::block(const ObjectKey& key) const {
    const auto* object = world().find(key);
    return object ? object->get<scene::Block>() : nullptr;
}

const scene::BlockGeometry& BlockTools::geometry(const ObjectKey& key, const scene::BlockShape& block) {
    auto [it, added] = shown_.try_emplace(key);
    if (added || !same_block(it->second.shape, block)) it->second = {block, scene::block_geometry(block)};
    return it->second.geometry;
}

std::optional<ObjectKey> BlockTools::chosen() const {
    auto& w = world();
    if (!w.active() || w.choice().size() != 1) return std::nullopt;
    const auto key = w.choice().front();
    return block(key) && w.why_fixed(key).empty() ? std::optional(key) : std::nullopt;
}

std::optional<std::size_t> BlockTools::chosen_face(const ObjectKey& key) const {
    return face_ && face_->first == key ? std::optional(face_->second) : std::nullopt;
}

void BlockTools::choose_face(const ObjectKey& key, const std::optional<std::size_t> face) {
    if (face) face_ = {key, *face};
    else face_.reset();
}

void BlockTools::update(const BlockFrame& frame) {
    frame_ = frame;
    has_mouse_ = false;
    if (!world().active()) {
        placing_.reset(); // (its object went with the live world)
        drag_.reset();
        face_.reset();
        shown_.clear();
        near_by_.clear();
        near_seen_ = ~0ull;
        return;
    }
    if (placing_ && placing_->ghost && !world().stepping()) placing_.reset(); // something ended its step
    if (placing_ && (frame.tab != Tab::edit || frame.tool != Tool::select)) drop_ghost();
    if (drag_ && !world().stepping()) drag_.reset();
    // The face goes with its figure.
    if (face_) {
        const auto* b = world().choice().size() == 1 && world().choice().front() == face_->first ? block(face_->first) : nullptr;
        if (!b || face_->second >= scene::face_count(*b)) face_.reset();
    }
    if (shown_.size() > 4096) shown_.clear();
}

// ---- Putting one --------------------------------------------------------------

bool BlockTools::figure_menu() {
    constexpr look::Icon icons[figure_kinds] = {look::Icon::cube, look::Icon::plane, look::Icon::wedge, look::Icon::cylinder, look::Icon::ball, look::Icon::stairs};
    bool taken = false;
    for (std::size_t i = 0; i < figure_kinds; ++i) {
        const auto kind = static_cast<FigureKind>(i);
        if (ImGui::MenuItem(look::label(icons[i], figure_name(kind).c_str()).c_str())) {
            begin_figure(kind);
            taken = true;
        }
    }
    return taken;
}

void BlockTools::begin_figure(const FigureKind kind) {
    if (placing_) drop_ghost();
    if (!world().active() || world().stepping()) return;
    placing_ = Placing{.kind = kind};
}

const std::vector<ObjectKey>& BlockTools::near_by() {
    auto& w = world();
    if (near_seen_ == w.revision()) return near_by_;
    near_seen_ = w.revision();
    near_by_.clear();
    const auto open = w.open_prefab();
    const auto here = view_.valid() ? view_.route(view_.eye()) : RoutePose{};
    for (const auto& key : open ? std::vector<SceneKey>{*open} : w.scenes()) {
        if (!open && (!key.is_tile() || std::abs(key.tile_x - here.tile_x) > 1 || std::abs(key.tile_z - here.tile_z) > 1 || !w.loaded(key))) continue;
        auto* s = w.scene(key);
        if (!s) continue;
        for (const auto* object : s->ordered())
            if (object->get<scene::Block>() && object->active_in_hierarchy()) near_by_.push_back({key, object->id()});
    }
    return near_by_;
}

std::optional<scene::BlockHit> BlockTools::hit(const ObjectKey& key, const PictureView::Ray& ray) {
    const auto* b = block(key);
    const auto pose = b ? world().route_pose(key) : std::nullopt;
    if (!pose) return std::nullopt;
    const auto m = view_.matrix(*pose);
    if (!(std::abs(glm::determinant(glm::dmat3(m))) > 1e-12)) return std::nullopt;
    const auto into = glm::inverse(m);
    return scene::ray_block(geometry(key, *b), glm::dvec3(into * glm::dvec4(ray.from, 1.0)), glm::dmat3(into) * ray.along);
}

std::optional<BlockTools::Surface> BlockTools::under(const ImVec2 screen, const std::optional<ObjectKey>& but) {
    const auto view = ui::game_view();
    if (!view_.valid() || view.size.x <= 0.0f || view.size.y <= 0.0f) return std::nullopt;
    const float x = (screen.x - view.pos.x) / view.size.x, y = (screen.y - view.pos.y) / view.size.y;
    if (x < 0.0f || y < 0.0f || x > 1.0f || y > 1.0f) return std::nullopt;
    const auto ray = view_.ray(screen);
    std::optional<Surface> out;
    double nearest = DBL_MAX;
    if (frame_.bridge && frame_.bridge->ground_under)
        if (const auto ground = frame_.bridge->ground_under(x, y)) {
            out = Surface{.place = view_.scene(ground->place), .normal = glm::normalize(glm::dvec3(ground->normal))};
            nearest = glm::dot(out->place - ray.from, ray.along);
        }
    for (const auto& key : near_by()) {
        if (but && key.scene == but->scene) {
            bool own = false; // itself, or a part of it
            for (const scene::Object* up = world().find(key); up; up = up->parent()) own = own || up->id() == but->id;
            if (own) continue;
        }
        const auto met = hit(key, ray);
        if (!met || met->at >= nearest || met->at <= 0.0) continue;
        nearest = met->at;
        const auto& part = geometry(key, *block(key)).faces[met->part];
        const auto turn = glm::dmat3(view_.matrix(*world().route_pose(key)));
        out = Surface{.place = ray.from + ray.along * met->at, .normal = glm::normalize(glm::transpose(glm::inverse(turn)) * part.normal), .block = key, .face = part.face, .part = met->part};
    }
    return out;
}

void BlockTools::put_ghost(const ImVec2 mouse) {
    const auto on = under(mouse, placing_->ghost);
    if (!on) return;
    auto at = view_.route(on->place);
    // On the grid as the gizmo's moves are (Ctrl: the other way).
    if (frame_.snap && frame_.snap->on != ImGui::GetIO().KeyCtrl) {
        at.position.x = snapped(at.position.x, frame_.snap->move);
        at.position.z = snapped(at.position.z, frame_.snap->move);
    }
    if (placing_->ghost) {
        world().set_route_pose(*placing_->ghost, at);
        return;
    }
    if (world().stepping()) return;
    const auto parts = figure_parts(placing_->kind);
    const auto name = placing_->kind == FigureKind::stairs ? figure_name(placing_->kind) : std::string();
    placing_->ghost = world().create_figure(parts, at, name, placing_->error, false);
    if (placing_->ghost) world().hold_step([this] { place(false); });
}

void BlockTools::place(const bool more) {
    if (!placing_ || !placing_->ghost) return;
    auto& w = world();
    auto made = *placing_->ghost;
    const auto kind = placing_->kind;
    placing_.reset();
    w.commit(tr("Place a figure"));
    if (const auto it = w.moved().find(made); it != w.moved().end()) made = it->second; // into the tile it stands in
    if (w.find(made)) w.choose(std::span(&made, 1));
    if (more) placing_ = Placing{.kind = kind};
}

void BlockTools::drop_ghost() {
    if (!placing_) return;
    const bool made = placing_->ghost.has_value();
    placing_.reset();
    if (made) world().cancel();
}

std::string BlockTools::status() const {
    if (!placing_) return {};
    if (!placing_->error.empty()) return placing_->error;
    return trf("%s: a click puts it, with Shift one more, Esc puts it away", figure_name(placing_->kind).c_str());
}

bool BlockTools::escape() {
    if (drag_) {
        drag_.reset();
        world().cancel();
        return true;
    }
    if (placing_) {
        drop_ghost();
        return true;
    }
    if (face_) {
        face_.reset();
        return true;
    }
    return false;
}

// ---- Over the picture ---------------------------------------------------------

bool BlockTools::has_handles() {
    return !placing_ && frame_.tab == Tab::edit && (frame_.tool == Tool::scale || frame_.tool == Tool::select) && chosen().has_value();
}

void BlockTools::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered) {
    if (!world().active() || frame_.tab != Tab::edit || !frame_.frame || !frame_.frame->edit_camera.valid) return;
    view_ = PictureView(frame_.frame->edit_camera, pos, size);
    if (!view_.valid()) return;
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
    draw_chosen(list);
    if (placing_) {
        if (hovered && !ImGui::IsMouseDown(ImGuiMouseButton_Right) && !ImGui::GetIO().KeyAlt) {
            put_ghost(ImGui::GetIO().MousePos);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) place(ImGui::GetIO().KeyShift);
        }
    } else {
        if (over_ && over_frame_ >= ImGui::GetFrameCount() - 1) draw_face(list, over_->first, over_->second, look::u32(look::colour::accent));
        else if (face_) draw_face(list, face_->first, face_->second, look::u32(look::colour::accent));
        draw_handles(pos, size, hovered);
    }
    list->PopClipRect();
}

void BlockTools::draw_chosen(ImDrawList* list) {
    constexpr std::size_t most = 4096;
    constexpr ImU32 active_colour = 0xff20e0ffu, colour = 0xffffa040u; // (a model's box's)
    const auto active = world().active_choice();
    std::size_t drawn = 0;
    std::vector<char> towards;
    for (const auto& chosen_one : world().choice()) {
        std::vector<const scene::Object*> stack;
        if (const auto* object = world().find(chosen_one)) stack.push_back(object);
        while (!stack.empty() && drawn < most) {
            const auto* object = stack.back();
            stack.pop_back();
            if (object->get<scene::Prefab>()) continue; // one box round it all
            stack.insert(stack.end(), object->children().begin(), object->children().end());
            const auto* b = object->get<scene::Block>();
            const ObjectKey key{chosen_one.scene, object->id()};
            const auto pose = b ? world().route_pose(key) : std::nullopt;
            if (!pose) continue;
            ++drawn;
            const auto& g = geometry(key, *b);
            const auto m = view_.matrix(*pose);
            // The eye in the block's own metres: which faces look at it.
            const auto eye = glm::dvec3(glm::inverse(m) * glm::dvec4(view_.eye(), 1.0));
            towards.assign(g.faces.size(), 0);
            for (std::size_t i = 0; i < g.faces.size(); ++i)
                towards[i] = glm::dot(g.faces[i].normal, eye - g.points[g.faces[i].corners.front()]) > 0.0;
            for (const auto& edge : g.edges) {
                if (!towards[edge.left] && !towards[edge.right]) continue;
                // A round face's own edges: its outline only.
                if (g.faces[edge.left].face == g.faces[edge.right].face && towards[edge.left] == towards[edge.right]) continue;
                view_.line(list, glm::dvec3(m * glm::dvec4(g.points[edge.a], 1.0)), glm::dvec3(m * glm::dvec4(g.points[edge.b], 1.0)),
                           active && *active == key ? active_colour : colour, look::px(2.0f));
            }
        }
    }
}

// A face's edges and a light ground on it; none: the whole figure's edges.
void BlockTools::draw_face(ImDrawList* list, const ObjectKey& key, const std::optional<std::size_t> face, const ImU32 colour) {
    const auto* b = block(key);
    const auto pose = b ? world().route_pose(key) : std::nullopt;
    if (!pose) return;
    const auto& g = geometry(key, *b);
    const auto m = view_.matrix(*pose);
    const auto place = [&](const std::uint32_t i) { return glm::dvec3(m * glm::dvec4(g.points[i], 1.0)); };
    const float width = look::px(2.0f);
    for (const auto& edge : g.edges) {
        const auto left = g.faces[edge.left].face, right = g.faces[edge.right].face;
        if (left == right || (face && left != *face && right != *face)) continue;
        view_.line(list, place(edge.a), place(edge.b), colour, width);
    }
    if (!face) return;
    const auto ground = (colour & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 46);
    for (const auto& part : g.faces) {
        if (part.face != *face) continue;
        const auto normal = glm::transpose(glm::inverse(glm::dmat3(m))) * part.normal;
        if (glm::dot(normal, place(part.corners.front()) - view_.eye()) >= 0.0) continue; // turned away
        std::vector<ImVec2> corners;
        for (const auto i : part.corners)
            if (const auto at = view_.point(place(i))) corners.push_back(*at);
        if (corners.size() == part.corners.size()) list->AddConvexPolyFilled(corners.data(), static_cast<int>(corners.size()), ground);
    }
}

// Six handles, a side each: dragged along their axis, the opposite side stays.
void BlockTools::draw_handles(const ImVec2 pos, const ImVec2 size, const bool hovered) {
    const auto& io = ImGui::GetIO();
    if (!drag_ && !has_handles()) return;
    const auto key = drag_ ? drag_->key : *chosen();
    const auto* b = block(key);
    const auto pose = b ? world().route_pose(key) : std::nullopt;
    if (!pose) return;
    if (drag_) {
        has_mouse_ = true;
        // The side where the mouse's ray passes nearest to the axis.
        const auto& d = *drag_;
        glm::dvec3 side = (d.low + d.high_corner) * 0.5;
        side[d.axis] = d.high ? d.high_corner[d.axis] : d.low[d.axis];
        const auto along = glm::dmat3(d.at)[d.axis] * (d.high ? 1.0 : -1.0);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const bool changed = std::abs(d.size - (d.high_corner - d.low)[d.axis]) > 1e-9;
            drag_.reset();
            if (changed) world().commit(tr("Change a figure's size"));
            else world().cancel();
            return;
        }
        if (const auto t = along_line(glm::dvec3(d.at * glm::dvec4(side, 1.0)), along, view_.ray(io.MousePos))) {
            const double was = (d.high_corner - d.low)[d.axis];
            const bool snapping = frame_.snap && frame_.snap->on != io.KeyCtrl;
            const double step = snapping ? static_cast<double>(frame_.snap->move) : 0.01;
            double wanted = std::abs(*t - d.grabbed) < 1e-9 ? was : snapped(was + *t - d.grabbed, step);
            wanted = std::clamp(wanted, snapping ? (std::max)(step, least_size) : least_size, scene::most_block_size);
            if (wanted != d.size) {
                drag_->size = wanted;
                auto shape = d.start;
                const auto moved = stretch_block(shape, d.axis, d.high, wanted, d.with_origin);
                auto to = d.pose;
                to.position += glm::dvec3(glm::dquat(d.pose.rotation) * (glm::dvec3(d.pose.scale) * moved));
                if (auto* object = world().find(key)) static_cast<scene::BlockShape&>(*object->get<scene::Block>()) = std::move(shape);
                world().set_route_pose(key, to);
                world().changed(key.scene);
            }
        }
    }
    const auto& g = geometry(key, *block(key));
    if (!g.ok()) return;
    const auto m = view_.matrix(world().route_pose(key).value_or(*pose));
    const auto middle = (g.low + g.high) * 0.5;
    auto* list = ImGui::GetWindowDrawList();
    struct Handle {
        int axis = 0;
        bool high = false;
        ImVec2 at{};
        ImVec2 side{};
        bool away = false;
        double far = 0.0;
    };
    std::vector<Handle> handles;
    for (int i = 0; i < 6; ++i) {
        const int axis = i / 2;
        const bool high = i % 2 == 1;
        auto side = middle;
        side[axis] = high ? g.high[axis] : g.low[axis];
        const auto place = glm::dvec3(m * glm::dvec4(side, 1.0));
        const auto out = glm::normalize(glm::dmat3(m)[axis]) * (high ? 1.0 : -1.0);
        // A little out of the side, on the screen, so that a thin figure's two do not meet.
        const auto from = view_.point(place), to = view_.point(place + out * view_.pixel(place) * static_cast<double>(look::px(handle_out)));
        if (!from || !to) continue;
        handles.push_back({.axis = axis, .high = high, .at = *to, .side = *from, .away = glm::dot(out, place - view_.eye()) > 0.0, .far = glm::distance(place, view_.eye())});
    }
    const Handle* over = nullptr;
    if (!drag_ && hovered && !io.KeyAlt && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        float best = look::px(handle_reach);
        for (const auto& h : handles) {
            const float away = std::hypot(h.at.x - io.MousePos.x, h.at.y - io.MousePos.y);
            if (away < best) best = away, over = &h;
        }
    }
    // Those behind first.
    std::vector<const Handle*> order;
    for (const auto& h : handles) order.push_back(&h);
    std::sort(order.begin(), order.end(), [](const Handle* a, const Handle* b) { return a->far > b->far; });
    for (const auto* h : order) {
        const bool lit = over == h || (drag_ && drag_->axis == h->axis && drag_->high == h->high);
        if (drag_ && !lit) continue;
        const auto colour = look::u32(axis_colour(h->axis), lit ? 1.0f : h->away ? 0.45f : 0.95f);
        const float half = look::px(lit ? 6.0f : 4.5f);
        list->AddLine(h->side, h->at, colour, look::px(1.5f));
        list->AddRectFilled({h->at.x - half, h->at.y - half}, {h->at.x + half, h->at.y + half}, colour, look::px(2.0f));
        list->AddRect({h->at.x - half, h->at.y - half}, {h->at.x + half, h->at.y + half}, lit ? IM_COL32_WHITE : IM_COL32(0, 0, 0, 150), look::px(2.0f), 0, look::px(1.0f));
        if (!lit) continue;
        // Its size there, in metres.
        const auto text = trf("%.2f m", g.size()[h->axis] * glm::length(glm::dmat3(m)[h->axis]));
        const auto room = ImGui::CalcTextSize(text.c_str());
        const float pad = look::px(5.0f);
        ImVec2 at{h->at.x + half + look::px(8.0f), h->at.y - room.y * 0.5f};
        if (at.x + room.x + pad > pos.x + size.x) at.x = h->at.x - half - look::px(8.0f) - room.x;
        list->AddRectFilled({at.x - pad, at.y - pad * 0.5f}, {at.x + room.x + pad, at.y + room.y + pad * 0.5f}, look::u32(look::colour::base, 0.88f), look::px(4.0f));
        list->AddText(at, look::u32(look::colour::text), text.c_str());
    }
    if (!over) return;
    has_mouse_ = true;
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left) || world().stepping()) return;
    auto drag = std::make_unique<Drag>();
    drag->key = key;
    drag->axis = over->axis;
    drag->high = over->high;
    drag->start = *block(key);
    drag->pose = *pose;
    drag->at = m;
    drag->low = g.low;
    drag->high_corner = g.high;
    drag->size = g.size()[over->axis];
    const auto* object = world().find(key);
    drag->with_origin = object->children().empty(); // what is under it stays where it is
    auto side = middle;
    side[over->axis] = over->high ? g.high[over->axis] : g.low[over->axis];
    drag->grabbed = along_line(glm::dvec3(m * glm::dvec4(side, 1.0)), glm::dmat3(m)[over->axis] * (over->high ? 1.0 : -1.0), view_.ray(io.MousePos)).value_or(0.0);
    world().touch(key);
    drag_ = std::move(drag);
}

void BlockTools::clicked_again(const ObjectKey& key, const float x, const float y) {
    const auto* b = block(key);
    const auto view = ui::game_view();
    if (!b || !view_.valid()) return;
    const auto met = hit(key, view_.ray({view.pos.x + x * view.size.x, view.pos.y + y * view.size.y}));
    if (!met) return;
    const auto face = geometry(key, *b).faces[met->part].face;
    choose_face(key, chosen_face(key) == face ? std::nullopt : std::optional<std::size_t>(face));
}

std::optional<std::string> BlockTools::material_over(const ObjectKey& key, const float x, const float y, const bool whole, const std::string& material, const bool drop) {
    const auto* b = block(key);
    const auto view = ui::game_view();
    if (!b || !view_.valid()) return std::nullopt;
    const auto met = hit(key, view_.ray({view.pos.x + x * view.size.x, view.pos.y + y * view.size.y}));
    if (!met) return std::nullopt;
    const std::size_t face = geometry(key, *b).faces[met->part].face;
    over_ = {key, whole ? std::nullopt : std::optional(face)};
    over_frame_ = ImGui::GetFrameCount();
    const auto name = whole ? std::string(tr("the whole figure")) : face_name(*b, face);
    if (!drop) return name;
    auto& w = world();
    if (w.stepping() || !w.why_fixed(key).empty()) return std::nullopt;
    w.touch(key);
    auto& shape = static_cast<scene::BlockShape&>(*w.find(key)->get<scene::Block>());
    for (std::size_t i = 0; i < scene::face_count(shape); ++i)
        if (whole || i == face) scene::face_look(shape, i)->material.path = material;
    w.changed(key.scene);
    w.commit(tr("A figure's material"));
    over_.reset();
    return name;
}

// ---- The Inspector --------------------------------------------------------------

std::string BlockTools::inspector(const std::span<const ObjectKey> keys, const bool read_only) {
    std::vector<ObjectKey> those;
    for (const auto& key : keys)
        if (block(key)) those.push_back(key);
    if (those.empty()) return {};
    auto& w = world();
    const auto lead = those.back();
    std::string done;
    const auto shape_of = [&](const ObjectKey& key) -> scene::BlockShape& { return *w.find(key)->get<scene::Block>(); };
    const auto change = [&](const char* step, const auto& work) {
        for (const auto& key : those) w.touch(key);
        for (const auto& key : those) work(key, shape_of(key));
        for (const auto& key : those) w.changed(key.scene);
        done = step;
    };
    ImGui::BeginDisabled(read_only);
    look::begin_form("##figure", 0.36f);
    {
        const auto& g = geometry(lead, shape_of(lead));
        look::form_wide(tr("Size, m"));
        double size[3]{g.size().x, g.size().y, g.size().z};
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (g.ok() && look::drag_axes("##size", size, 3, 0.02f, "%.2f", read_only)) {
            const auto was = g.size();
            const glm::dvec3 now{size[0], size[1], size[2]};
            change(tr("Change a figure's size"), [&](const ObjectKey& key, scene::BlockShape& shape) {
                auto own = geometry(key, shape).size();
                for (int k = 0; k < 3; ++k)
                    if (now[k] != was[k]) own[k] = std::clamp(now[k], least_size, scene::most_block_size);
                (void)scene::resize_block(shape, own);
            });
        }
    }
    // A round one's sides.
    const bool round = std::all_of(those.begin(), those.end(), [&](const ObjectKey& key) { return shape_of(key).rounds.size() == 1; });
    if (round) {
        const auto first = shape_of(lead).rounds.front();
        const bool ball = scene::is_ball(first);
        int sides = static_cast<int>(first.sides);
        look::form_row(tr("Sides round it"));
        if (ImGui::SliderInt("##sides", &sides, ball ? 4 : static_cast<int>(scene::least_round_sides), static_cast<int>(ball ? scene::most_ball_sides : scene::most_cylinder_sides), "%d", ImGuiSliderFlags_AlwaysClamp))
            change(tr("A figure's sides"), [&](const ObjectKey&, scene::BlockShape& shape) { shape.rounds.front().sides = static_cast<std::uint32_t>(sides); });
        look::form_row(tr("Smooth"));
        bool smooth = first.smooth;
        if (ImGui::Checkbox("##smooth", &smooth)) change(tr("A figure's sides"), [&](const ObjectKey&, scene::BlockShape& shape) { shape.rounds.front().smooth = smooth; });
    }
    // Which face: the one chosen in the picture, or all of them.
    const auto face = those.size() == 1 ? chosen_face(lead) : std::nullopt;
    if (those.size() == 1) {
        const auto& shape = shape_of(lead);
        const auto& g = geometry(lead, shape);
        look::form_row(tr("Face"));
        const auto shown = face ? face_name(shape, *face) : std::string(tr("All faces"));
        if (ImGui::BeginCombo("##face", shown.c_str())) {
            if (ImGui::Selectable(tr("All faces"), !face)) choose_face(lead, std::nullopt);
            for (std::size_t i = 0; i < scene::face_count(shape); ++i)
                if (g.has(i) && ImGui::Selectable(face_name(shape, i).c_str(), face == i)) choose_face(lead, i);
            ImGui::EndCombo();
        }
    }
    const auto each = [&](scene::BlockShape& shape, const auto& work) {
        for (std::size_t i = 0; i < scene::face_count(shape); ++i)
            if (!face || *face == i) work(i, *scene::face_look(shape, i));
    };
    const auto look_now = *scene::face_look(shape_of(lead), face.value_or(0));
    const auto same = [&](const auto& member) {
        bool out = true;
        for (const auto& key : those) each(shape_of(key), [&](std::size_t, const scene::BlockLook& l) { out = out && member(l) == member(look_now); });
        return out;
    };
    look::form_wide(tr("Material"));
    auto material = look_now.material.path;
    if (materials_.field("##figure_material", material, same([](const scene::BlockLook& l) { return l.material.path; })))
        change(tr("A figure's material"), [&](const ObjectKey&, scene::BlockShape& shape) { each(shape, [&](std::size_t, scene::BlockLook& l) { l.material.path = material; }); });
    // How the picture lies. (Values they differ in: the first one's, dim.)
    const auto pair_row = [&](const char* label, const char* id, const auto& member, const double low, const double high, const char* step) {
        look::form_wide(label);
        const bool alike = same([&](const scene::BlockLook& l) { return l.*member; });
        double now[2]{(look_now.*member).x, (look_now.*member).y};
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (!alike) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.55f);
        const bool moved = look::drag_axes(id, now, 2, 0.01f, "%.2f", read_only);
        if (!alike) ImGui::PopStyleVar();
        if (!moved) return;
        const bool x = now[0] != (look_now.*member).x, y = now[1] != (look_now.*member).y;
        change(step, [&](const ObjectKey&, scene::BlockShape& shape) {
            each(shape, [&](std::size_t, scene::BlockLook& l) {
                if (x) (l.*member).x = std::clamp(now[0], low, high);
                if (y) (l.*member).y = std::clamp(now[1], low, high);
            });
        });
    };
    pair_row(tr("One picture covers, m"), "##step", &scene::BlockLook::step, 0.01, 1000.0, tr("Lay a figure's picture"));
    pair_row(tr("Picture's shift, m"), "##shift", &scene::BlockLook::shift, -1000.0, 1000.0, tr("Lay a figure's picture"));
    look::form_row(tr("Picture's turn"));
    {
        auto turn = static_cast<float>(look_now.turn);
        if (ImGui::DragFloat("##turn", &turn, 0.5f, -180.0f, 180.0f, "%.1f°", ImGuiSliderFlags_AlwaysClamp))
            change(tr("Lay a figure's picture"), [&](const ObjectKey&, scene::BlockShape& shape) { each(shape, [&](std::size_t, scene::BlockLook& l) { l.turn = turn; }); });
    }
    look::end_form();
    if (look::button(look::Icon::fullscreen, face ? tr("Fit to the face") : tr("Fit to each face")))
        change(tr("Lay a figure's picture"), [&](const ObjectKey& key, scene::BlockShape& shape) {
            const auto g = geometry(key, shape);
            each(shape, [&](const std::size_t i, scene::BlockLook&) { (void)scene::fit_face(shape, g, i); });
        });
    ImGui::EndDisabled();
    return done;
}

// ---- MCP ------------------------------------------------------------------------

namespace {

[[nodiscard]] double number_of(const json5::Value* value, const double otherwise) { return value && value->is_number() ? value->number : otherwise; }
[[nodiscard]] std::string text_of(const json5::Value* value) { return value && value->is_string() ? value->string : std::string(); }

template <int N>
[[nodiscard]] std::optional<glm::vec<N, double>> numbers_of(const json5::Value* value) {
    if (!value || !value->is_array() || value->items.size() != static_cast<std::size_t>(N)) return std::nullopt;
    glm::vec<N, double> out{0.0};
    for (int k = 0; k < N; ++k) {
        const auto& one = value->items[static_cast<std::size_t>(k)];
        if (!one.is_number()) return std::nullopt;
        out[k] = one.number;
    }
    return out;
}

template <int N>
[[nodiscard]] json5::Value numbers(const glm::vec<N, double>& value) {
    std::vector<json5::Value> out;
    for (int k = 0; k < N; ++k) out.push_back(mcp::number_value(std::round(value[k] * 1e6) / 1e6));
    return mcp::array_value(std::move(out));
}

[[nodiscard]] json5::Value list_schema(const std::size_t count, const char* words) {
    return mcp::object_value({{"type", mcp::string_value("array")},
                              {"items", mcp::object_value({{"type", mcp::string_value("number")}})},
                              {"minItems", mcp::number_value(static_cast<double>(count))},
                              {"maxItems", mcp::number_value(static_cast<double>(count))},
                              {"description", mcp::string_value(words)}});
}

// A face as the tools name it: the same in every language.
[[nodiscard]] std::string face_id(const scene::BlockShape& block, const std::size_t face) {
    if (scene::face_is_round(block, face)) return "round";
    const auto& n = block.faces[face].normal;
    constexpr const char* sides[3][2] = {{"left", "right"}, {"bottom", "top"}, {"front", "back"}};
    for (int k = 0; k < 3; ++k)
        if (std::abs(n[k]) > 1.0 - 1e-7) return sides[k][n[k] > 0.0 ? 1 : 0];
    return std::to_string(face);
}

} // namespace

std::optional<std::size_t> BlockTools::face_named(const scene::BlockShape& block, const json5::Value& value, std::string& error) {
    if (value.is_number() && value.number >= 0.0 && value.number < static_cast<double>(scene::face_count(block))) return static_cast<std::size_t>(value.number);
    if (value.is_string())
        for (std::size_t i = 0; i < scene::face_count(block); ++i)
            if (face_id(block, i) == value.string) return i;
    error = "no such face; it has:";
    for (std::size_t i = 0; i < scene::face_count(block); ++i) error += (i ? ", " : " ") + face_id(block, i);
    return std::nullopt;
}

json5::Value BlockTools::describe(const ObjectKey& key, const bool corners) {
    const auto* b = block(key);
    const auto& g = geometry(key, *b);
    std::vector<json5::Value> faces;
    for (std::size_t i = 0; i < scene::face_count(*b); ++i) {
        if (!g.has(i)) continue;
        const auto& l = *scene::face_look(*b, i);
        faces.push_back(mcp::object_value({{"face", mcp::string_value(face_id(*b, i))},
                                           {"number", mcp::number_value(static_cast<double>(i))},
                                           {"material", mcp::string_value(l.material.path)},
                                           {"step", numbers<2>(l.step)},
                                           {"shift", numbers<2>(l.shift)},
                                           {"turn", mcp::number_value(l.turn)}}));
    }
    auto out = mcp::object_value({{"key", objects_.key_value(key)}, {"label", mcp::string_value(World::label(*world().find(key)))}, {"size", numbers<3>(g.size())}});
    if (!b->rounds.empty()) mcp::set_member(out, "sides", mcp::number_value(b->rounds.front().sides));
    if (const auto pose = world().route_pose(key))
        mcp::set_member(out, "route_place", mcp::object_value({{"tile_x", mcp::number_value(pose->tile_x)},
                                                               {"tile_z", mcp::number_value(pose->tile_z)},
                                                               {"x", mcp::number_value(pose->position.x)},
                                                               {"y", mcp::number_value(pose->position.y)},
                                                               {"z", mcp::number_value(pose->position.z)}}));
    mcp::set_member(out, "faces", mcp::array_value(std::move(faces)));
    if (corners) {
        std::vector<json5::Value> points;
        for (const auto& point : g.points) points.push_back(numbers<3>(point));
        mcp::set_member(out, "corners", mcp::array_value(std::move(points)));
    }
    return out;
}

void BlockTools::add_tools(mcp::Endpoint& endpoint) {
    using mcp::enum_schema;
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto strict = [](const json5::Value& value) { return json5::write(value, {.strict = true}); };

    endpoint.add_tool({
        .name = "figures_list",
        .title = "The figures of a tile",
        .description = "The figures (docs/editor.md, \"Figures\": cubes, planes, wedges, cylinders, spheres, blocks) of a tile's scene, or of a prefab's: "
                       "each one's key, its size in metres (x, y up, z), where it stands, and its faces with the material and how the picture lies on it "
                       "(step: metres one picture covers across and up; shift, metres; turn, degrees). At most 200, from offset.",
        .input_schema = object_schema({{"tile_x", typed_schema("integer", "The tile's X.")},
                                       {"tile_z", typed_schema("integer", "The tile's Z.")},
                                       {"prefab", typed_schema("string", "A prefab's file instead (\"Prefabs/lamp.prefab.json5\").")},
                                       {"offset", typed_schema("integer", "The first one (0 default).")}}),
        .call =
            [this, strict](const json5::Value& args, const mcp::Reply& reply) {
                auto& w = world();
                if (!w.active()) return reply(mcp::text_result("the live world is off: open the project whose built route the game shows", true));
                const auto prefab = text_of(args.find("prefab"));
                const auto scene = prefab.empty() ? SceneKey::tile(static_cast<std::int32_t>(number_of(args.find("tile_x"), 0)), static_cast<std::int32_t>(number_of(args.find("tile_z"), 0)))
                                                  : w.prefab_scene(prefab);
                auto* s = w.scene(scene);
                if (!s) return reply(mcp::text_result("no such scene", true));
                const auto offset = static_cast<std::size_t>((std::max)(0.0, number_of(args.find("offset"), 0)));
                std::size_t count = 0;
                std::vector<json5::Value> out;
                for (const auto* object : s->ordered()) {
                    if (!object->get<scene::Block>()) continue;
                    if (count++ >= offset && out.size() < 200) out.push_back(describe({scene, object->id()}));
                }
                reply(mcp::text_result(strict(mcp::object_value({{"count", mcp::number_value(static_cast<double>(count))}, {"figures", mcp::array_value(std::move(out))}}))));
            },
    });

    const auto look_schema = [](std::vector<std::pair<std::string, json5::Value>> more) {
        std::vector<std::pair<std::string, json5::Value>> all{
            {"material", typed_schema("string", "A shared material's file in Content/ (materials_list), \"\" none.")},
            {"step", list_schema(2, "Metres one picture covers: across, up.")},
            {"shift", list_schema(2, "The picture's shift, metres: right, up.")},
            {"turn", typed_schema("number", "The picture's turn, degrees.")},
        };
        for (auto& one : all) more.push_back(std::move(one));
        return more;
    };
    // The looks given laid on one face, or on all.
    const auto lay = [](scene::BlockShape& shape, const std::optional<std::size_t> face, const json5::Value& args) {
        for (std::size_t i = 0; i < scene::face_count(shape); ++i) {
            if (face && *face != i) continue;
            auto& l = *scene::face_look(shape, i);
            if (const auto* v = args.find("material"); v && v->is_string()) l.material.path = v->string;
            if (const auto v = numbers_of<2>(args.find("step"))) l.step = glm::clamp(*v, 0.01, 1000.0);
            if (const auto v = numbers_of<2>(args.find("shift"))) l.shift = *v;
            if (const auto* v = args.find("turn"); v && v->is_number()) l.turn = v->number;
        }
    };

    endpoint.add_tool({
        .name = "figure_create",
        .title = "Put a figure",
        .description = "A new figure (docs/editor.md, \"Figures\") at a route place: tile_x, tile_z, x, z metres in the tile, y the height of its bottom (left "
                       "out: the ground's there), yaw degrees (0 north, 90 east). kind: cube, plane, wedge, cylinder, sphere or stairs (a group of cubes). "
                       "size: metres, x across, y up, z along. The material on every face. One step of the undo; the new figure is chosen.",
        .input_schema = object_schema(look_schema({{"kind", enum_schema({"cube", "plane", "wedge", "cylinder", "sphere", "stairs"}, "Which figure.")},
                                                   {"size", list_schema(3, "Metres: x, y (up), z. Left out: its usual one.")},
                                                   {"sides", typed_schema("integer", "A round one's sides (24).")},
                                                   {"name", typed_schema("string", "Its name.")},
                                                   {"tile_x", typed_schema("integer", "The tile's X.")},
                                                   {"tile_z", typed_schema("integer", "The tile's Z.")},
                                                   {"x", typed_schema("number", "Metres east in the tile.")},
                                                   {"y", typed_schema("number", "Height, metres (left out: the ground's).")},
                                                   {"z", typed_schema("number", "Metres north in the tile.")},
                                                   {"yaw", typed_schema("number", "Degrees, 0 north, 90 east.")}}),
                                      {"kind", "tile_x", "tile_z", "x", "z"}),
        .changes = true,
        .call =
            [this, strict, lay](const json5::Value& args, const mcp::Reply& reply) {
                reply(objects_.in_step([&] {
                    const auto kind = text_of(args.find("kind"));
                    const auto it = std::find(std::begin(figure_ids), std::end(figure_ids), kind);
                    if (it == std::end(figure_ids)) return mcp::text_result("not made: no such kind", true);
                    for (const char* needed : {"tile_x", "tile_z", "x", "z"})
                        if (const auto* value = args.find(needed); !value || !value->is_number())
                            return mcp::text_result(std::string("not made: ") + needed + " is needed (a number)", true);
                    RoutePose at;
                    at.tile_x = static_cast<std::int32_t>(number_of(args.find("tile_x"), 0));
                    at.tile_z = static_cast<std::int32_t>(number_of(args.find("tile_z"), 0));
                    at.position = {number_of(args.find("x"), 0), number_of(args.find("y"), 0), number_of(args.find("z"), 0)};
                    if (!args.find("y") && frame_.bridge && frame_.bridge->ground_at)
                        if (const auto on = frame_.bridge->ground_at({at.tile_x, at.tile_z, at.position.x, at.position.y, at.position.z})) at.position.y = on->place.y;
                    at.rotation = glm::angleAxis(glm::radians(static_cast<float>(number_of(args.find("yaw"), 0))), glm::vec3{0.0f, 1.0f, 0.0f});
                    const auto size = numbers_of<3>(args.find("size"));
                    if (size && (std::min)({size->x, size->y, size->z}) < least_size) return mcp::text_result("not made: a size is less than 1 cm", true);
                    if (size && (std::max)({size->x, size->y, size->z}) > scene::most_block_size) return mcp::text_result("not made: a size is more than 1000 m", true);
                    auto parts = figure_parts(static_cast<FigureKind>(it - std::begin(figure_ids)), size, static_cast<std::uint32_t>(std::clamp(number_of(args.find("sides"), 24), 3.0, 64.0)));
                    for (auto& part : parts) lay(part.shape, std::nullopt, args);
                    std::string error;
                    const auto made = world().create_figure(parts, at, text_of(args.find("name")).empty() && parts.size() > 1 ? figure_name(FigureKind::stairs) : text_of(args.find("name")), error);
                    if (!made) return mcp::text_result("not made: " + error, true);
                    if (block(*made)) return mcp::text_result(strict(describe(*made)));
                    std::vector<json5::Value> out;
                    for (const auto* child : world().find(*made)->children())
                        if (child->get<scene::Block>()) out.push_back(describe({made->scene, child->id()}));
                    return mcp::text_result(strict(mcp::object_value({{"key", objects_.key_value(*made)}, {"figures", mcp::array_value(std::move(out))}})));
                }));
            },
    });

    endpoint.add_tool({
        .name = "figure_edit",
        .title = "A figure's size, faces and materials",
        .description = "Changes a figure (its key as figures_list gives it): size, metres, from the middle of its bottom (the picture is not stretched); sides and "
                       "smooth of a round one; material, step, shift, turn on one face (face: its name or number from figures_list) or, without face, on "
                       "all of them; fit: the picture laid once over each. One step of the undo.",
        .input_schema = object_schema(look_schema({{"tile_x", typed_schema("integer", "The tile scene's X.")},
                                                   {"tile_z", typed_schema("integer", "The tile scene's Z.")},
                                                   {"prefab", typed_schema("string", "A prefab's own figure: the prefab's file.")},
                                                   {"id", typed_schema("integer", "The object's id in its scene.")},
                                                   {"size", list_schema(3, "Metres: x, y (up), z.")},
                                                   {"sides", typed_schema("integer", "A round one's sides.")},
                                                   {"smooth", typed_schema("boolean", "A round one lit as the curve.")},
                                                   {"face", mcp::object_value({{"description", mcp::string_value("top, bottom, left, right, front, back, round, or a number.")}})},
                                                   {"fit", typed_schema("boolean", "The picture laid once over the face.")}}),
                                      {"id"}),
        .changes = true,
        .call =
            [this, strict, lay](const json5::Value& args, const mcp::Reply& reply) {
                reply(objects_.in_step([&] {
                    auto& w = world();
                    const auto key = objects_.key_of(args);
                    if (!key || !block(*key)) return mcp::text_result("not a figure: its key as figures_list gives it is needed", true);
                    if (const auto why = w.why_fixed(*key); !why.empty()) return mcp::text_result("not changed: " + why, true);
                    auto shape = static_cast<const scene::BlockShape&>(*block(*key));
                    std::optional<std::size_t> face;
                    if (const auto* named = args.find("face"); named && !named->is_null()) {
                        std::string error;
                        face = face_named(shape, *named, error);
                        if (!face) return mcp::text_result(error, true);
                    }
                    if (const auto* given = args.find("size")) {
                        const auto size = numbers_of<3>(given);
                        if (!size || scene::resize_block(shape, *size) != scene::BlockRefusal::none) return mcp::text_result("not changed: a size is from 1 mm to 1000 m", true);
                    }
                    for (auto& round : shape.rounds) {
                        if (const auto* v = args.find("sides"); v && v->is_number())
                            round.sides = static_cast<std::uint32_t>(std::clamp(v->number, scene::is_ball(round) ? 4.0 : 3.0, static_cast<double>(scene::is_ball(round) ? scene::most_ball_sides : scene::most_cylinder_sides)));
                        if (const auto* v = args.find("smooth"); v && v->is_boolean()) round.smooth = v->boolean;
                    }
                    lay(shape, face, args);
                    if (const auto* fit = args.find("fit"); fit && fit->is_boolean() && fit->boolean) {
                        const auto g = scene::block_geometry(shape);
                        for (std::size_t i = 0; i < scene::face_count(shape); ++i)
                            if (!face || *face == i) (void)scene::fit_face(shape, g, i);
                    }
                    if (!same_block(shape, *block(*key))) {
                        w.touch(*key);
                        static_cast<scene::BlockShape&>(*w.find(*key)->get<scene::Block>()) = std::move(shape);
                        w.changed(key->scene);
                        w.commit(tr("Change a figure"));
                    }
                    return mcp::text_result(strict(describe(*key)));
                }));
            },
    });
}

} // namespace openrts::editor
