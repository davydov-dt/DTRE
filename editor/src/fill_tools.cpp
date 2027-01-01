// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "fill_tools.hpp"

#include "fill_ui.hpp"
#include "terrain_tools.hpp"

#include <openrts/assets/content_resolver.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>

namespace openrts::editor {

namespace json5 = core::json5;
using namespace fill_ui;
using ui::tr;
using ui::trf;

namespace {

constexpr double tile_size = formats::route_tile_size;
// The preview's dots at most (a share of a big circle's instances).
constexpr std::size_t preview_most = 1500;
// A row's marks in the picture at most, and their colours.
constexpr std::size_t row_marks_most = 2000;
constexpr ImU32 row_colour = IM_COL32(110, 220, 120, 255);
constexpr ImU32 run_colour = IM_COL32(120, 190, 255, 230);
// A scatter_preview call's circle stays in the picture this many frames.
constexpr int shown_frames = 240;

[[nodiscard]] double number_of(const json5::Value* value, const double otherwise) {
    return value && value->is_number() ? value->number : otherwise;
}
[[nodiscard]] bool bool_of(const json5::Value* value, const bool otherwise) {
    return value && value->is_boolean() ? value->boolean : otherwise;
}
[[nodiscard]] std::string string_of(const json5::Value* value, std::string otherwise = {}) {
    return value && value->is_string() ? value->string : std::move(otherwise);
}

// A route place from MCP's {tile_x, tile_z, x, z}; none off the map (tiles
// to 16384 each way).
[[nodiscard]] std::optional<RoutePoint> point_from(const json5::Value& value) {
    if (!value.is_object()) return std::nullopt;
    for (const char* needed : {"tile_x", "tile_z", "x", "z"})
        if (const auto* v = value.find(needed); !v || !v->is_number()) return std::nullopt;
    const RoutePoint point{number_of(value.find("tile_x"), 0) * tile_size + number_of(value.find("x"), 0),
                           number_of(value.find("tile_z"), 0) * tile_size + number_of(value.find("z"), 0)};
    constexpr double farthest = 16384.0 * tile_size;
    if (!(std::abs(point.x) <= farthest) || !(std::abs(point.z) <= farthest)) return std::nullopt;
    return point;
}

// The models' colours in the picture's preview and beside their rows.
[[nodiscard]] ImU32 model_colour(const std::size_t index) {
    static constexpr ImU32 colours[] = {IM_COL32(110, 220, 120, 255), IM_COL32(255, 200, 90, 255),  IM_COL32(120, 190, 255, 255), IM_COL32(240, 130, 200, 255),
                                        IM_COL32(170, 240, 230, 255), IM_COL32(250, 150, 110, 255), IM_COL32(200, 170, 255, 255), IM_COL32(220, 230, 120, 255)};
    return colours[index % std::size(colours)];
}

// A file's name without its folders; a prefab's as the Hierarchy tells it.
[[nodiscard]] std::string short_name(const std::string& file) {
    if (scene::prefab_file(file)) return scene::prefab_name(file);
    const auto slash = file.find_last_of("/\\");
    return slash == std::string::npos ? file : file.substr(slash + 1);
}

// A brush's settings from JSON (the settings file, an MCP call): those
// given, the rest as `base` has them.
[[nodiscard]] ScatterBrush brush_from(const json5::Value& v, ScatterBrush base) {
    if (const auto* models = v.find("models"); models && models->is_array()) {
        base.models.clear();
        for (const auto& item : models->items) {
            if (item.is_string() && !item.string.empty()) {
                base.models.push_back({item.string, 1.0});
            } else if (item.is_object()) {
                auto file = string_of(item.find("model"));
                if (!file.empty()) base.models.push_back({std::move(file), std::clamp(number_of(item.find("share"), 1.0), 0.0, 1000.0)});
            }
        }
    }
    base.radius = std::clamp(number_of(v.find("radius"), base.radius), scatter_least_radius, scatter_most_radius);
    base.density = std::clamp(number_of(v.find("density"), base.density), scatter_least_density, scatter_most_density);
    base.erase = bool_of(v.find("erase"), base.erase);
    base.seed = static_cast<std::uint32_t>(std::clamp(number_of(v.find("seed"), base.seed), 0.0, 4294967295.0));
    base.random_turn = bool_of(v.find("random_turn"), base.random_turn);
    base.size_min = std::clamp(number_of(v.find("size_min"), base.size_min), 0.01, 100.0);
    base.size_max = std::clamp(number_of(v.find("size_max"), base.size_max), 0.01, 100.0);
    base.lean = bool_of(v.find("lean"), base.lean);
    base.max_slope = std::clamp(number_of(v.find("max_slope"), base.max_slope), 0.0, 90.0);
    base.limit_heights = bool_of(v.find("limit_heights"), base.limit_heights);
    base.height_min = number_of(v.find("height_min"), base.height_min);
    base.height_max = number_of(v.find("height_max"), base.height_max);
    base.track_clearance = std::clamp(number_of(v.find("track_clearance"), base.track_clearance), 0.0, scatter_most_clearance);
    base.clearings = std::clamp(number_of(v.find("clearings"), base.clearings), 0.0, 1.0);
    return base;
}

[[nodiscard]] json5::Value brush_value(const ScatterBrush& brush) {
    std::vector<json5::Value> models;
    for (const auto& model : brush.models)
        models.push_back(mcp::object_value({{"model", mcp::string_value(model.file)}, {"share", mcp::number_value(model.share)}}));
    return mcp::object_value({
        {"models", mcp::array_value(std::move(models))},
        {"radius", mcp::number_value(brush.radius)},
        {"density", mcp::number_value(brush.density)},
        {"erase", mcp::boolean_value(brush.erase)},
        {"seed", mcp::number_value(brush.seed)},
        {"random_turn", mcp::boolean_value(brush.random_turn)},
        {"size_min", mcp::number_value(brush.size_min)},
        {"size_max", mcp::number_value(brush.size_max)},
        {"lean", mcp::boolean_value(brush.lean)},
        {"max_slope", mcp::number_value(brush.max_slope)},
        {"limit_heights", mcp::boolean_value(brush.limit_heights)},
        {"height_min", mcp::number_value(brush.height_min)},
        {"height_max", mcp::number_value(brush.height_max)},
        {"track_clearance", mcp::number_value(brush.track_clearance)},
        {"clearings", mcp::number_value(brush.clearings)},
    });
}

constexpr const char* side_keys[] = {"left", "right", "both"};
constexpr const char* mode_ids[] = {"brush", "row", "road", "platform", "fence"};

// A row's settings from JSON (the settings file, an MCP call): those
// given, the rest as `base` has them. `offset` is the row's own way's.
[[nodiscard]] RowSettings row_from(const json5::Value& v, RowSettings base) {
    base.model = string_of(v.find("model"), base.model);
    if (const auto along = string_of(v.find("along")); along == "track") base.along = RowAlong::track;
    else if (along == "line") base.along = RowAlong::line;
    base.step = std::clamp(number_of(v.find("step"), base.step), row_least_step, row_most_step);
    base.offset_track = std::clamp(number_of(v.find("offset_track"), base.offset_track), 0.0, row_most_offset);
    base.offset_line = std::clamp(number_of(v.find("offset_line"), base.offset_line), 0.0, row_most_offset);
    if (const auto* offset = v.find("offset"); offset && offset->is_number())
        (base.along == RowAlong::track ? base.offset_track : base.offset_line) = std::clamp(offset->number, 0.0, row_most_offset);
    const auto side = string_of(v.find("side"));
    for (int i = 0; i < 3; ++i)
        if (side == side_keys[i]) base.side = static_cast<RowSide>(i);
    base.follow = bool_of(v.find("follow"), base.follow);
    base.turn = std::clamp(number_of(v.find("turn"), base.turn), -360.0, 360.0);
    return base;
}

[[nodiscard]] json5::Value row_value(const RowSettings& row) {
    return mcp::object_value({
        {"model", mcp::string_value(row.model)},
        {"along", mcp::string_value(row.along == RowAlong::track ? "track" : "line")},
        {"step", mcp::number_value(row.step)},
        {"offset_track", mcp::number_value(row.offset_track)},
        {"offset_line", mcp::number_value(row.offset_line)},
        {"side", mcp::string_value(side_keys[static_cast<int>(row.side)])},
        {"follow", mcp::boolean_value(row.follow)},
        {"turn", mcp::number_value(row.turn)},
    });
}

// What the preview was made for: the place (half a metre) and the brush.
[[nodiscard]] std::string preview_key(const ScatterBrush& brush, const RoutePoint& at, const std::size_t count) {
    char text[256];
    std::snprintf(text, sizeof text, "%lld %lld %.2f %.3f %u %.1f %d %.1f %.1f %.1f %.2f %zu|", static_cast<long long>(std::llround(at.x * 2.0)),
                  static_cast<long long>(std::llround(at.z * 2.0)), brush.radius, brush.density, brush.seed, brush.max_slope, brush.limit_heights ? 1 : 0,
                  brush.height_min, brush.height_max, brush.track_clearance, brush.clearings, count);
    std::string key = text;
    for (const auto& model : brush.models) {
        std::snprintf(text, sizeof text, "%.3f;", model.share);
        key += text;
    }
    return key;
}

} // namespace

FillTools::FillTools() {
    field_.set_ground([this](const RoutePoint& point) { return ground(point); });
}

std::optional<double> FillTools::ground(const RoutePoint& point) const {
    return frame_.terrain ? frame_.terrain->tiles().height(point) : std::nullopt;
}

// A row stands on a road and a platform too (lamps, benches).
std::optional<double> FillTools::stand(const RoutePoint& point) {
    const auto under = ground(point), road = roads_.surface_at(point.x, point.z);
    return road && (!under || *road > *under) ? road : under;
}

FillTools::~FillTools() = default;

void FillTools::update(const FillFrame& frame) {
    frame_ = frame;
    attach();
    // The tool changed (or the tab) during a stroke: it ends there.
    const bool on = frame_.tool == Tool::fill && frame_.tab == Tab::edit;
    if (field_.stroking() && !on) end_stroke();
    // The tool taken with a road or a platform chosen: its own part.
    if (on && !std::exchange(was_on_, on)) {
        if (roads_.chosen()) set_mode(FillMode::road);
        else if (platforms_.chosen()) set_mode(FillMode::platform);
        else if (fences_.chosen()) set_mode(FillMode::fence);
    }
    was_on_ = on;
    // (The fences and the platforms first: the roads ask where they stand.)
    fences_.update(frame_, on && mode_ == FillMode::fence);
    platforms_.update(frame_, on && mode_ == FillMode::platform);
    roads_.update(frame_, on && mode_ == FillMode::road);
}

void FillTools::set_mode(const FillMode mode) {
    if (mode == mode_) return;
    if (field_.stroking()) end_stroke();
    mode_ = mode;
    last_result_.clear();
}

void FillTools::set_mode(const std::string_view id) {
    for (std::size_t i = 0; i < std::size(mode_ids); ++i)
        if (id == mode_ids[i]) set_mode(static_cast<FillMode>(i));
}

bool FillTools::take_material(const ImVec2 pos, const ImVec2 size) {
    if (!frame_.frame || !frame_.bridge || !frame_.bridge->ground_under || size.x < 1.0f || size.y < 1.0f || !ImGui::GetDragDropPayload()) return false;
    const auto mouse = ImGui::GetIO().MousePos;
    const float x = (mouse.x - pos.x) / size.x, y = (mouse.y - pos.y) / size.y;
    if (x < 0.0f || y < 0.0f || x > 1.0f || y > 1.0f) return false;
    const auto hit = frame_.bridge->ground_under(x, y);
    if (!hit) return false;
    const glm::dvec3 at{hit->place.tile_x * tile_size + hit->place.x, hit->place.y, hit->place.tile_z * tile_size + hit->place.z};
    return fences_.take_material(pos, size, at) || platforms_.take_material(pos, size, at) || roads_.take_material(pos, size, at);
}

void FillTools::attach() {
    const bool active = frame_.world && frame_.world->active() && frame_.project;
    // The tiles the game reads have what is planted in them.
    if (frame_.world && frame_.world != wired_world_) {
        wired_world_ = frame_.world;
        frame_.world->set_tile_extras([this](const std::int32_t tile_x, const std::int32_t tile_z, std::vector<formats::WorldObjectPlacement>& out) {
            field_.placements(tile_x, tile_z, out);
        });
    }
    field_.attach(active ? frame_.world : nullptr, active && frame_.frame ? frame_.frame->route_content : nullptr);
    if (active && frame_.world->track_revision() != track_seen_) {
        track_seen_ = frame_.world->track_revision();
        field_.track_changed();
        // A row begun along the track that was: begun again.
        if (row_start_) row_reset();
        row_taken_.clear();
    }
    if (!active && (row_start_ || !row_points_.empty())) row_reset();
    field_.settle();
}

const track::TrackPathIndex& FillTools::track_index() {
    const bool active = frame_.world && frame_.world->active();
    const std::uint64_t revision = active ? frame_.world->track_revision() : 0;
    if (revision != track_index_seen_) {
        track_index_seen_ = revision;
        track_index_ = {};
        if (active)
            if (const auto* track_scene = frame_.world->scene(SceneKey::track_scene()))
                track_index_ = track::index_track_paths(*track_scene, frame_.world->track_pieces());
    }
    return track_index_;
}

void FillTools::end_stroke() {
    if (!field_.stroking()) return;
    const bool erase = field_.stroke_brush() && field_.stroke_brush()->erase;
    const auto result = field_.end(erase ? tr("Scatter eraser") : tr("Scatter brush"));
    count_frame_ = -1000;
    preview_key_.clear();
    if (!result.error.empty()) last_result_ = result.error;
    else if (erase) last_result_ = trf("Taken away: %zu", result.removed);
    else last_result_ = result.full ? trf("Planted: %zu (the most a stroke plants)", result.planted) : trf("Planted: %zu", result.planted);
}

bool FillTools::escape() {
    if (roads_.escape() || platforms_.escape() || fences_.escape()) return true;
    if (field_.stroking()) {
        field_.cancel();
        preview_key_.clear();
        last_result_ = tr("The stroke is undone (Esc).");
        return true;
    }
    if (frame_.tool == Tool::fill && mode_ == FillMode::row && (row_start_ || !row_points_.empty())) {
        row_reset();
        last_result_ = tr("The row is dropped (Esc).");
        return true;
    }
    return false;
}

std::optional<ImVec2> FillTools::on_screen(const double x, const double y, const double z, const ImVec2 pos, const ImVec2 size) const {
    const auto& camera = frame_.frame->edit_camera;
    const glm::dvec3 origin{camera.origin.tile_x * tile_size + camera.origin.x, camera.origin.y, camera.origin.tile_z * tile_size + camera.origin.z};
    const glm::vec3 p(glm::dvec3(x, y, z) - origin);
    const glm::mat4 projection = glm::perspective(camera.fov, camera.aspect, 0.05f, 10000.0f);
    const glm::vec4 clip = projection * camera.view * glm::vec4(p, 1.0f);
    if (clip.w <= 0.05f) return std::nullopt;
    const float sx = clip.x / clip.w, sy = clip.y / clip.w;
    if (std::abs(sx) > 1.05f || std::abs(sy) > 1.05f) return std::nullopt;
    return ImVec2{pos.x + (sx + 1.0f) * 0.5f * size.x, pos.y + (1.0f - sy) * 0.5f * size.y};
}

void FillTools::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered) {
    has_mouse_ = false;
    cursor_.reset();
    const bool seen = frame_.world && frame_.world->active() && frame_.tab == Tab::edit && frame_.frame && frame_.frame->edit_camera.valid;
    if (seen && size.x >= 1.0f && size.y >= 1.0f) {
        ImGui::GetWindowDrawList()->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
        roads_.draw_chosen(pos, size);
        platforms_.draw_chosen(pos, size);
        fences_.draw_chosen(pos, size);
        ImGui::GetWindowDrawList()->PopClipRect();
    }
    const bool on = seen && frame_.tool == Tool::fill;
    if (!on) {
        if (field_.stroking()) end_stroke();
        preview_.clear();
        preview_key_.clear();
        return;
    }
    const auto& io = ImGui::GetIO();
    if ((hovered || field_.stroking()) && frame_.bridge && frame_.bridge->ground_under && size.x > 0.0f && size.y > 0.0f) {
        const float x = (io.MousePos.x - pos.x) / size.x, y = (io.MousePos.y - pos.y) / size.y;
        if (x >= 0.0f && y >= 0.0f && x <= 1.0f && y <= 1.0f)
            if (const auto hit = frame_.bridge->ground_under(x, y)) cursor_ = hit->place;
    }
    if (mode_ == FillMode::row) {
        if (field_.stroking()) end_stroke();
        row_in_picture(pos, size, hovered);
        return;
    }
    if (mode_ == FillMode::road || mode_ == FillMode::platform || mode_ == FillMode::fence) {
        if (field_.stroking()) end_stroke();
        std::optional<glm::dvec3> at;
        if (cursor_) at = glm::dvec3{cursor_->tile_x * tile_size + cursor_->x, cursor_->y, cursor_->tile_z * tile_size + cursor_->z};
        if (mode_ == FillMode::road) {
            roads_.draw_in_picture(pos, size, hovered, at);
            has_mouse_ = roads_.has_mouse();
        } else if (mode_ == FillMode::fence) {
            fences_.draw_in_picture(pos, size, hovered, at);
            has_mouse_ = fences_.has_mouse();
        } else {
            platforms_.draw_in_picture(pos, size, hovered, at);
            has_mouse_ = platforms_.has_mouse();
        }
        return;
    }
    // A scatter_preview call's place while the mouse is elsewhere.
    pinned_ = !cursor_ && !field_.stroking() && shown_cursor_ && ImGui::GetFrameCount() < shown_until_;
    if (pinned_) cursor_ = shown_cursor_;
    const ScatterBrush& shown = pinned_ ? shown_brush_ : brush_;
    // A press starts a stroke (Alt turns the view, the right button flies
    // it); Ctrl: the other of planting and erasing.
    if (!field_.stroking() && hovered && cursor_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt) {
        auto brush = brush_;
        brush.erase = brush_.erase != io.KeyCtrl;
        if (field_.begin(brush)) {
            has_mouse_ = true;
            field_.to(route_point(*cursor_));
            preview_.clear();
        }
        return;
    }
    if (field_.stroking()) {
        has_mouse_ = true;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            end_stroke();
            return;
        }
        if (cursor_) field_.to(route_point(*cursor_));
        return;
    }
    // What a press here would plant: a dot an instance, its model's colour.
    const bool erase = shown.erase != (io.KeyCtrl && !pinned_);
    if (!cursor_ || erase || shown.models.empty()) {
        preview_.clear();
        preview_key_.clear();
        return;
    }
    const auto at = route_point(*cursor_);
    if (auto key = preview_key(shown, at, field_.count()); key != preview_key_) {
        preview_key_ = std::move(key);
        preview_ = field_.preview(shown, at, preview_most);
    }
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
    // As big as the interface's text makes them: seen on a large screen too.
    const float dot = (std::max)(2.5f, ImGui::GetFontSize() * 0.2f);
    for (const auto& spot : preview_)
        if (const auto p = on_screen(spot.at.x, spot.y, spot.at.z, pos, size)) {
            list->AddCircleFilled(*p, dot + 1.0f, IM_COL32(0, 0, 0, 170));
            list->AddCircleFilled(*p, dot, model_colour(spot.model));
        }
    list->PopClipRect();
}

void FillTools::shortcuts(const bool picture) {
    if (frame_.tool != Tool::fill || (!picture && !roads_.drawing() && !platforms_.drawing() && !fences_.drawing()) || ImGui::GetIO().WantTextInput) return;
    if (mode_ == FillMode::road) {
        roads_.shortcuts();
        return;
    }
    if (mode_ == FillMode::platform) {
        platforms_.shortcuts();
        return;
    }
    if (mode_ == FillMode::fence) {
        fences_.shortcuts();
        return;
    }
    if (mode_ == FillMode::row) {
        if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) row_place();
        if (ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) line_key(false);
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) brush_.radius = (std::max)(scatter_least_radius, brush_.radius / 1.25);
    if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) brush_.radius = (std::min)(scatter_most_radius, brush_.radius * 1.25);
}

bool FillTools::line_key(const bool again) {
    if (frame_.tool != Tool::fill || mode_ != FillMode::row) return false;
    const bool begun = row_start_ || !row_points_.empty();
    if (again) {
        if (row_taken_.empty()) return begun;
        std::tie(row_points_, row_start_, row_run_, row_end_) = std::move(row_taken_.back());
        row_taken_.pop_back();
        return true;
    }
    if (!begun) {
        row_taken_.clear(); // the project's step goes first now
        return false;
    }
    row_taken_.emplace_back(row_points_, row_start_, row_run_, row_end_);
    // Along the track: its end, then its start.
    if (!row_points_.empty()) {
        row_points_.pop_back();
    } else if (row_end_) {
        row_end_.reset();
    } else {
        row_start_.reset();
        row_run_ = {};
    }
    return true;
}

BrushMark FillTools::mark() const {
    BrushMark mark;
    if (frame_.tool != Tool::fill || frame_.tab != Tab::edit || mode_ != FillMode::brush || !frame_.world || !frame_.world->active() || !cursor_) return mark;
    const auto* stroke = field_.stroke_brush();
    const auto& brush = pinned_ ? shown_brush_ : brush_;
    const bool erase = stroke ? stroke->erase : brush.erase != (ImGui::GetIO().KeyCtrl && !pinned_);
    mark.shown = true;
    mark.active = field_.stroking();
    mark.centre = *cursor_;
    mark.radius = static_cast<float>(stroke ? stroke->radius : brush.radius);
    mark.inner = mark.radius * 0.75f;
    mark.colour = erase ? glm::vec4{1.0f, 0.4f, 0.35f, 1.0f} : glm::vec4{0.45f, 1.0f, 0.5f, 1.0f};
    return mark;
}

std::string FillTools::status() const {
    const auto count = unsaved();
    return count > 0 ? trf("planting: %zu tiles not saved", count) : std::string();
}

void FillTools::ground_changed(const std::span<const TerrainUpdate> updates) {
    if (!field_.attached()) return;
    for (const auto& update : updates) {
        if (!update.whole && !update.heights) continue;
        const double west = update.tile_x * tile_size - tile_size * 0.5, north = update.tile_z * tile_size + tile_size * 0.5;
        RouteArea area{west, north - tile_size, west + tile_size, north};
        // The cells changed (rows from the north, 2 m a cell), a cell wider.
        if (!update.whole) {
            area.west = west + 2.0 * update.column0 - 2.0;
            area.east = west + 2.0 * (update.column0 + update.columns) + 2.0;
            area.north = north - 2.0 * update.row0 + 2.0;
            area.south = north - 2.0 * (update.row0 + update.rows) - 2.0;
        }
        field_.ground_changed(area);
    }
}

// Settings

json5::Value FillTools::settings_json() const {
    auto value = brush_value(brush_);
    mcp::set_member(value, "row", row_value(row_));
    mcp::set_member(value, "road", roads_.settings_json());
    mcp::set_member(value, "platform", platforms_.settings_json());
    mcp::set_member(value, "fence", fences_.settings_json());
    mcp::set_member(value, "mode", mcp::string_value(mode_ids[static_cast<std::size_t>(mode_)]));
    mcp::set_member(value, "more", mcp::boolean_value(more_brush_));
    mcp::set_member(value, "row_more", mcp::boolean_value(more_row_));
    return value;
}

void FillTools::load_settings(const json5::Value& value) {
    if (!value.is_object()) return;
    brush_ = brush_from(value, brush_);
    if (const auto* row = value.find("row"); row && row->is_object()) row_ = row_from(*row, row_);
    if (const auto* road = value.find("road")) roads_.load_settings(*road);
    if (const auto* platform = value.find("platform")) platforms_.load_settings(*platform);
    if (const auto* fence = value.find("fence")) fences_.load_settings(*fence);
    set_mode(string_of(value.find("mode")));
    more_brush_ = bool_of(value.find("more"), more_brush_);
    more_row_ = bool_of(value.find("row_more"), more_row_);
}

// The window

void FillTools::add_model(const std::string& file) {
    if (file.empty()) return;
    const auto key = core::fold_case(file);
    for (const auto& model : brush_.models)
        if (core::fold_case(model.file) == key) return;
    brush_.models.push_back({file, 1.0});
}

// The file's place in the game's files, for its picture: found as the game
// finds a placed model's (a bare name a shape of the route's SHAPES, then
// GLOBAL's; a project's model by its path in the route).
std::string FillTools::model_picture(const std::string& file) const {
    const auto* content = frame_.world ? frame_.world->content() : nullptr;
    if (content != pictures_of_) {
        pictures_of_ = content;
        pictures_.clear();
    }
    if (const auto it = pictures_.find(file); it != pictures_.end()) return it->second;
    const bool bare = file.find('/') == std::string::npos && file.find('\\') == std::string::npos;
    const auto vfs = frame_.bridge && frame_.bridge->vfs ? frame_.bridge->vfs() : nullptr;
    if (vfs && content) {
        const assets::ContentResolver resolver(vfs);
        const assets::AssetContext context{.route_name = std::string(content->route().filename())};
        if (const auto resolved = resolver.resolve(assets::AssetKind::shape, file, context); resolved.found())
            return pictures_[file] = resolved.resolved_path->str();
    }
    // Not there yet (a model not built): where it will be.
    if (!bare) return frame_.project ? "ROUTES/" + frame_.project->id + "/" + file : file;
    return "GLOBAL/SHAPES/" + file;
}

// A model's picture (the Assets window's; a grey square till it is made),
// a strip of `strip` along its foot (0: none).
void FillTools::model_picture_at(const std::string& file, const float size, const ImU32 strip) {
    const auto at = ImGui::GetCursorScreenPos();
    const auto shown = frame_.picture                               ? frame_.picture(model_picture(file))
                       : frame_.bridge && frame_.bridge->thumbnail ? frame_.bridge->thumbnail(model_picture(file))
                                                                   : Thumbnail{.state = Thumbnail::State::failed};
    const bool ready = shown.state == Thumbnail::State::ready && shown.texture;
    if (ready) ImGui::Image(shown.texture, {size, size});
    else ImGui::Dummy({size, size});
    auto* list = ImGui::GetWindowDrawList();
    if (!ready) list->AddRectFilled(at, {at.x + size, at.y + size}, IM_COL32(60, 64, 70, 255), 3.0f);
    if (!ready && scene::prefab_file(file)) {
        const char* icon = ui::look::glyph(ui::look::Icon::prefab);
        const float high = size * 0.5f;
        const auto wide = ImGui::GetFont()->CalcTextSizeA(high, FLT_MAX, 0.0f, icon);
        list->AddText(ImGui::GetFont(), high, {at.x + (size - wide.x) * 0.5f, at.y + (size - wide.y) * 0.5f}, ImGui::GetColorU32(ImGuiCol_Text), icon);
    }
    if (strip != 0) list->AddRectFilled({at.x, at.y + size - 5.0f}, {at.x + size, at.y + size}, strip);
}

std::optional<std::string> FillTools::chosen_model() const {
    if (!frame_.world || !frame_.world->active()) return std::nullopt;
    const auto chosen = frame_.world->active_choice();
    const auto* object = chosen ? frame_.world->find(*chosen) : nullptr;
    const auto* model = object ? object->get<scene::Model>() : nullptr;
    if (!model || model->file.path.empty()) return std::nullopt;
    return model->file.path;
}

std::optional<std::string> FillTools::chosen_prefab() const {
    if (!frame_.world || !frame_.world->active()) return std::nullopt;
    const auto chosen = frame_.world->active_choice();
    const auto* object = chosen ? frame_.world->find(*chosen) : nullptr;
    const auto* copy = object ? object->get<scene::Prefab>() : nullptr;
    if (!copy || copy->file.path.empty()) return std::nullopt;
    return copy->file.path;
}

void FillTools::models_ui() {
    const float picture = ImGui::GetFrameHeight() * 2.0f + ImGui::GetStyle().ItemSpacing.y;
    double sum = 0.0;
    for (const auto& model : brush_.models) sum += (std::max)(0.0, model.share);
    std::optional<std::size_t> removed;
    const float rows = static_cast<float>((std::max)(std::size_t{1}, (std::min)(brush_.models.size(), std::size_t{5})));
    const float height = rows * (picture + ImGui::GetStyle().ItemSpacing.y) + ImGui::GetStyle().WindowPadding.y * 2.0f;
    if (ImGui::BeginChild("##fill_models", {0.0f, height}, ImGuiChildFlags_Borders)) {
        if (brush_.models.empty()) ui::wrapped_hint(tr("Drag models here from the Assets window: trees, bushes, stones."));
        for (std::size_t i = 0; i < brush_.models.size(); ++i) {
            auto& model = brush_.models[i];
            ImGui::PushID(static_cast<int>(i));
            // Its picture, its colour in the preview.
            model_picture_at(model.file, picture, model_colour(i));
            ImGui::SameLine();
            ImGui::BeginGroup();
            const auto share = sum > 0.0 ? (std::max)(0.0, model.share) / sum * 100.0 : 0.0;
            const auto name = short_name(model.file);
            const char* remove = tr("Remove##fill_model");
            const float remove_width = ImGui::CalcTextSize(remove, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + (std::max)(40.0f, ImGui::GetContentRegionAvail().x));
            ImGui::TextUnformatted(trf("%s: %.0f %%", name.c_str(), share).c_str());
            ImGui::PopTextWrapPos();
            ImGui::SetNextItemWidth((std::max)(40.0f, ImGui::GetContentRegionAvail().x - remove_width - ImGui::GetStyle().ItemSpacing.x));
            auto weight = static_cast<float>(model.share);
            if (ImGui::SliderFloat("##share", &weight, 0.0f, 10.0f, tr("share %.1f"))) model.share = weight;
            ImGui::SameLine();
            if (ImGui::Button(remove)) removed = i;
            ImGui::EndGroup();
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    // A model dropped from the Assets window: into the mix.
    if (ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload("OPENRTS_ASSET")) {
            const std::string file(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
            const auto low = core::fold_case(file);
            if (low.ends_with(".s") || low.ends_with(".gltf") || low.ends_with(".glb")) add_model(file);
        }
        if (ImGui::AcceptDragDropPayload("OPENRTS_PREFAB")) last_result_ = tr("The brush plants models. A prefab goes into a row.");
        ImGui::EndDragDropTarget();
    }
    if (removed) brush_.models.erase(brush_.models.begin() + static_cast<std::ptrdiff_t>(*removed));
    // The chosen object's model: into the mix (a tree already standing).
    if (const auto model = chosen_model()) {
        bool there = false;
        for (const auto& each : brush_.models) there = there || core::fold_case(each.file) == core::fold_case(*model);
        if (!there && ui::wrapped_button(tr("Add the chosen object's model"))) add_model(*model);
    }
}

// The row

void FillTools::row_reset() {
    row_points_.clear();
    row_start_.reset();
    row_run_ = {};
    row_end_.reset();
    row_taken_.clear();
    row_hover_.reset();
    row_shown_ = {};
    row_shown_key_.clear();
}

RowPlan FillTools::row_plan(const std::optional<glm::dvec3>& cursor) {
    const auto on_ground = [this](const RoutePoint& point) { return stand(point); };
    if (row_.along == RowAlong::track) {
        if (!row_start_ || row_run_.empty()) return {};
        auto end = row_end_;
        if (!end && cursor)
            if (const auto near = row_run_.nearest({cursor->x, cursor->z})) end = near->first;
        return end ? row_along_track(row_run_, 0.0, *end, row_, on_ground) : RowPlan{};
    }
    auto points = row_points_;
    if (cursor) points.push_back(*cursor);
    return points.size() >= 2 ? row_along_line(points, row_, on_ground) : RowPlan{};
}

RowPlan FillTools::plan_row(const RowSettings& settings, const std::span<const glm::dvec3> points) {
    const auto on_ground = [this](const RoutePoint& point) { return stand(point); };
    if (settings.along == RowAlong::line) return row_along_line(points, settings, on_ground);
    RowPlan plan;
    const auto* track_scene = frame_.world && frame_.world->active() ? frame_.world->scene(SceneKey::track_scene()) : nullptr;
    if (points.size() < 2) plan.error = tr("A row along the track needs two places: its start and its end.");
    else if (!track_scene) plan.error = tr("The route has no track scene.");
    if (!plan.error.empty()) return plan;
    const auto start = track::nearest_track_place(track_index(), points[0], row_track_reach);
    if (!start) {
        plan.error = tr("No track within 30 m of the first place.");
        return plan;
    }
    const auto run = track_run(*track_scene, frame_.world->track_pieces(), {start->track, start->path, start->distance});
    const auto end = run.nearest({points[1].x, points[1].z});
    if (!end || end->second > row_track_reach) {
        plan.error = tr("The second place is not on the track's run from the first (within 30 m of it; through switches the straighter way).");
        return plan;
    }
    return row_along_track(run, 0.0, end->first, settings, on_ground);
}

bool FillTools::row_place() {
    if (!frame_.world || !frame_.world->active()) return false;
    if (row_.model.empty()) {
        last_result_ = tr("Choose the row's model first.");
        return false;
    }
    const auto plan = row_plan(std::nullopt);
    if (plan.spots.empty()) {
        last_result_ = row_.along == RowAlong::track ? tr("Click the row's start and its end on the track first.") : tr("Click two points of the line first.");
        return false;
    }
    std::string error;
    const auto made = place_row(*frame_.world, plan, row_, tr("Row of objects"), error);
    if (made.empty()) {
        last_result_ = error;
        return false;
    }
    last_result_ = plan.full ? trf("Placed: %zu (the most a row has)", made.size()) : trf("Placed: %zu", made.size());
    row_reset();
    return true;
}

void FillTools::row_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered) {
    const auto& io = ImGui::GetIO();
    std::optional<glm::dvec3> cursor;
    if (cursor_ && hovered) {
        const auto at = route_point(*cursor_);
        cursor = glm::dvec3{at.x, cursor_->y, at.z};
    }
    const bool clicked = cursor && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt;
    if (clicked) row_taken_.clear();
    row_hover_.reset();
    if (row_.along == RowAlong::track) {
        if (!row_start_) {
            // The track under the cursor: where a click starts the row.
            if (cursor) row_hover_ = track::nearest_track_place(track_index(), *cursor, row_track_reach);
            if (clicked && row_hover_)
                if (const auto* track_scene = frame_.world->scene(SceneKey::track_scene())) {
                    row_start_ = track::TrackSpot{row_hover_->track, row_hover_->path, row_hover_->distance};
                    row_run_ = track_run(*track_scene, frame_.world->track_pieces(), *row_start_);
                    row_end_.reset();
                    last_result_.clear();
                }
        } else if (clicked) {
            if (const auto near = row_run_.nearest({cursor->x, cursor->z})) row_end_ = near->first;
        }
    } else if (clicked) {
        row_points_.push_back(*cursor);
        last_result_.clear();
    }
    has_mouse_ = clicked;

    // What it would place: worked out again when what it is made of changes.
    char text[240];
    std::snprintf(text, sizeof text, "%d %.3f %.3f %d %d %.2f %zu %d %.2f %llu %s|", static_cast<int>(row_.along), row_.step, row_.offset(),
                  static_cast<int>(row_.side), row_.follow ? 1 : 0, row_.turn, row_points_.size(), row_start_ ? 1 : 0, row_end_.value_or(-1e9),
                  static_cast<unsigned long long>(frame_.world->track_revision()), cursor ? "c" : "");
    std::string key = text;
    const bool follows = cursor && !(row_.along == RowAlong::track && row_end_);
    if (follows) {
        std::snprintf(text, sizeof text, "%.1f %.1f", cursor->x, cursor->z);
        key += text;
    }
    if (key != row_shown_key_) {
        row_shown_key_ = std::move(key);
        row_shown_ = row_plan(follows ? cursor : std::nullopt);
    }

    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
    // The run.
    std::optional<ImVec2> before;
    for (const auto& point : row_shown_.line) {
        const auto p = on_screen(point.x, point.y + 0.2, point.z, pos, size);
        if (p && before) list->AddLine(*before, *p, run_colour, 2.0f);
        before = p;
    }
    // Its objects: a post where each stands, a tick the way it looks.
    const auto every = (std::max)(std::size_t{1}, (row_shown_.spots.size() + row_marks_most - 1) / row_marks_most);
    for (std::size_t i = 0; i < row_shown_.spots.size(); i += every) {
        const auto& spot = row_shown_.spots[i];
        const auto foot = on_screen(spot.at.x, spot.y, spot.at.z, pos, size);
        if (!foot) continue;
        if (const auto top = on_screen(spot.at.x, spot.y + 4.0, spot.at.z, pos, size)) {
            list->AddLine(*foot, *top, IM_COL32(0, 0, 0, 160), 4.0f);
            list->AddLine(*foot, *top, row_colour, 2.0f);
        }
        if (const auto nose = on_screen(spot.at.x + std::sin(spot.yaw) * 1.5, spot.y, spot.at.z + std::cos(spot.yaw) * 1.5, pos, size))
            list->AddLine(*foot, *nose, row_colour, 2.0f);
        list->AddCircleFilled(*foot, 4.0f, IM_COL32(0, 0, 0, 160));
        list->AddCircleFilled(*foot, 3.0f, row_colour);
    }
    // The start on the track (the track under the cursor before it), a line's corners.
    const auto handle = [&](const glm::dvec3& at) {
        if (const auto p = on_screen(at.x, at.y, at.z, pos, size)) {
            list->AddCircle(*p, 7.0f, IM_COL32(0, 0, 0, 180), 0, 3.5f);
            list->AddCircle(*p, 7.0f, run_colour, 0, 2.0f);
        }
    };
    if (row_.along == RowAlong::track) {
        if (row_start_ && !row_run_.empty()) handle(row_run_.at(0.0).position);
        else if (row_hover_) handle(row_hover_->pose.position);
    } else {
        for (const auto& point : row_points_) handle(point);
    }
    list->PopClipRect();
}

void FillTools::row_ui() {
    // Its model: one, with its picture.
    const float picture = ImGui::GetFrameHeight() * 2.0f + ImGui::GetStyle().ItemSpacing.y;
    if (ImGui::BeginChild("##row_model", {0.0f, picture + ImGui::GetStyle().WindowPadding.y * 2.0f}, ImGuiChildFlags_Borders)) {
        if (row_.model.empty()) {
            ui::wrapped_hint(tr("Drag a model or a prefab here from the Assets window."));
        } else {
            model_picture_at(row_.model, picture, 0);
            ImGui::SameLine();
            ImGui::BeginGroup();
            ui::wrapped_text(short_name(row_.model).c_str());
            if (ImGui::Button(tr("Remove##row_model"))) row_.model.clear();
            ImGui::EndGroup();
        }
    }
    ImGui::EndChild();
    if (ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload("OPENRTS_ASSET")) {
            const std::string file(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
            const auto low = core::fold_case(file);
            if (low.ends_with(".s") || low.ends_with(".gltf") || low.ends_with(".glb")) row_.model = file;
        }
        if (const auto* payload = ImGui::AcceptDragDropPayload("OPENRTS_PREFAB"))
            row_.model.assign(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
        ImGui::EndDragDropTarget();
    }
    if (const auto model = chosen_model(); model && core::fold_case(*model) != core::fold_case(row_.model))
        if (ui::wrapped_button(tr("Take the chosen object's model"))) row_.model = *model;
    if (const auto prefab = chosen_prefab(); prefab && scene::prefab_key(*prefab) != scene::prefab_key(row_.model))
        if (ui::wrapped_button(tr("Take the chosen copy's prefab"))) row_.model = *prefab;
    ImGui::Spacing();

    // Along the track or a line drawn; a change begins the row again.
    const char* ways[] = {tr("Along the track"), tr("Along a line")};
    int way = row_.along == RowAlong::track ? 0 : 1;
    if (choice_buttons(ways, 2, way)) {
        row_.along = way == 0 ? RowAlong::track : RowAlong::line;
        row_reset();
    }
    float_row(tr("Step"), "##row_step", row_.step, 0.5f, 500.0f, tr("%.1f m"), true);
    if (row_.along == RowAlong::track) float_row(tr("Offset from the track's axis"), "##row_offset", row_.offset_track, 0.0f, 30.0f, tr("%.1f m"));
    else float_row(tr("Offset from the line"), "##row_offset", row_.offset_line, 0.0f, 30.0f, tr("%.1f m"));
    ui::wrapped_text(tr("Side"));
    const char* sides[] = {tr("On the left"), tr("On the right"), tr("On both sides")};
    int side = static_cast<int>(row_.side);
    if (choice_buttons(sides, 3, side)) row_.side = static_cast<RowSide>(side);
    ImGui::SetNextItemOpen(more_row_, ImGuiCond_Once);
    more_row_ = ImGui::CollapsingHeader(tr("More##row"));
    if (more_row_) {
        ui::wrapped_checkbox(tr("Turned along the run"), &row_.follow);
        float_row(tr("Turn more"), "##row_turn", row_.turn, -180.0f, 180.0f, "%.0f\xC2\xB0");
    }
    ImGui::Separator();

    // What to do next, what it would place.
    const bool ready = row_.along == RowAlong::track ? row_start_ && row_end_ : row_points_.size() >= 2;
    const char* next = nullptr;
    if (frame_.tool != Tool::fill) next = nullptr;
    else if (row_.along == RowAlong::track) next = !row_start_ ? tr("Click the row's start on the track.") : !row_end_ ? tr("Click its end on the track.") : tr("Enter places it; a click moves its end.");
    else next = !ready ? tr("Click the line's points on the ground.") : tr("Enter places it; Backspace takes the last point away.");
    if (next) ui::wrapped_hint(next);
    if (!row_shown_.spots.empty()) {
        ui::wrapped_text((row_shown_.full ? trf("Objects: %zu (the most a row has), the run %.0f m", row_shown_.spots.size(), row_shown_.length)
                                          : trf("Objects: %zu, the run %.0f m", row_shown_.spots.size(), row_shown_.length))
                             .c_str());
    }
    if (!last_result_.empty()) ui::wrapped_text(last_result_.c_str());
    const char* place = tr("Place (Enter)");
    const char* again = tr("Start over (Esc)");
    ImGui::BeginDisabled(!ready || row_.model.empty());
    if (ImGui::Button(place)) row_place();
    ImGui::EndDisabled();
    ui::same_line_for(again);
    ImGui::BeginDisabled(!row_start_ && row_points_.empty());
    if (ImGui::Button(again)) row_reset();
    ImGui::EndDisabled();
}

void FillTools::brush_ui() {
    models_ui();
    ImGui::Spacing();
    // Planting or erasing (Ctrl in the picture: the other).
    const char* plant = tr("Plant");
    const char* erase = tr("Erase (Ctrl)");
    for (int i = 0; i < 2; ++i) {
        const bool on = brush_.erase == (i == 1);
        if (i > 0) ui::same_line_for(erase);
        if (ui::look::button(ui::look::Icon::none, i == 0 ? plant : erase, {.selected = on})) brush_.erase = i == 1;
    }
    float_row(tr("Radius ([ and ] in the picture)"), "##fill_radius", brush_.radius, static_cast<float>(scatter_least_radius),
              static_cast<float>(scatter_most_radius), tr("%.1f m"), true);
    float_row(tr("Density, instances on 100 m2"), "##fill_density", brush_.density, 0.05f, 100.0f, "%.2f", true);
    ImGui::SetNextItemOpen(more_brush_, ImGuiCond_Once);
    more_brush_ = ImGui::CollapsingHeader(tr("More##fill"));
    if (more_brush_) {
        ui::wrapped_checkbox(tr("Random turn"), &brush_.random_turn);
        row_label(tr("Size: from and to"));
        auto low = static_cast<float>(brush_.size_min), high = static_cast<float>(brush_.size_max);
        if (ImGui::DragFloatRange2("##fill_size", &low, &high, 0.01f, 0.1f, 5.0f, "%.2f", "%.2f")) {
            brush_.size_min = low;
            brush_.size_max = high;
        }
        ui::wrapped_checkbox(tr("Lean with the slope"), &brush_.lean);
        float_row(tr("Slope no steeper than"), "##fill_slope", brush_.max_slope, 0.0f, 90.0f, "%.0f\xC2\xB0");
        ui::wrapped_checkbox(tr("Only between the heights"), &brush_.limit_heights);
        if (brush_.limit_heights) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            auto bottom = static_cast<float>(brush_.height_min), top = static_cast<float>(brush_.height_max);
            if (ImGui::DragFloatRange2("##fill_heights", &bottom, &top, 0.5f, -500.0f, 9000.0f, tr("%.1f m"), tr("%.1f m"))) {
                brush_.height_min = bottom;
                brush_.height_max = top;
            }
        }
        float_row(tr("Clearance from the track"), "##fill_clearance", brush_.track_clearance, 0.0f, static_cast<float>(scatter_most_clearance), tr("%.1f m"));
        float_row(tr("Clearings"), "##fill_clearings", brush_.clearings, 0.0f, 1.0f, "%.2f");
        row_label(tr("Seed"));
        const char* another = tr("Another seed##fill_seed");
        ImGui::SetNextItemWidth((std::max)(60.0f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(another, nullptr, true).x
                                                      - ImGui::GetStyle().FramePadding.x * 2.0f - ImGui::GetStyle().ItemSpacing.x));
        auto seed = static_cast<int>(brush_.seed & 0x7FFFFFFFu);
        if (ImGui::InputInt("##fill_seed", &seed, 0)) brush_.seed = static_cast<std::uint32_t>((std::max)(0, seed));
        ImGui::SameLine();
        if (ImGui::Button(another)) brush_.seed = std::random_device{}() & 0xFFFFFu;
    }
}

void FillTools::draw_window() {
    const bool tool_on = frame_.tool == Tool::fill;
    const bool chosen = tool_on && last_tool_ != Tool::fill;
    if (!tool_on && last_tool_ == Tool::fill) window_open_ = false; // its tab goes with the tool
    last_tool_ = frame_.tool;
    if (chosen) window_open_ = true;
    if (!window_open_) return;
    ui::dockable_next_window();
    ImGui::SetNextWindowSize({380.0f, 620.0f}, ImGuiCond_FirstUseEver);
    if (chosen) ImGui::SetNextWindowFocus();
    const std::string title = std::string(tr("Fill")) + "###editor_fill";
    if (!ImGui::Begin(title.c_str(), &window_open_)) {
        ImGui::End();
        return;
    }
    if (!frame_.world || !frame_.world->active()) {
        ui::wrapped_hint(tr("The map is filled on the open project's built route (the Edit tab)."));
        ImGui::End();
        return;
    }
    if (!tool_on) ui::wrapped_hint(tr("Choose the Fill tool (I) to paint in the picture."));
    // The brush, a row of objects, a road, a platform, a fence.
    const char* modes[] = {tr("Brush"), tr("Row"), tr("Road"), tr("Platform"), tr("Fence")};
    int mode = static_cast<int>(mode_);
    if (choice_buttons(modes, 5, mode)) set_mode(static_cast<FillMode>(mode));
    ImGui::Separator();
    if (mode_ == FillMode::road) {
        roads_.draw_ui();
        ImGui::End();
        return;
    }
    if (mode_ == FillMode::platform) {
        platforms_.draw_ui();
        ImGui::End();
        return;
    }
    if (mode_ == FillMode::fence) {
        fences_.draw_ui();
        ImGui::End();
        return;
    }
    if (mode_ == FillMode::row) {
        row_ui();
        ImGui::End();
        return;
    }
    brush_ui();
    ImGui::Separator();
    if (ImGui::GetFrameCount() - count_frame_ > 30) {
        count_frame_ = ImGui::GetFrameCount();
        count_ = field_.count();
    }
    if (field_.stroking()) {
        const auto now = field_.progress();
        ui::wrapped_text((now.removed > 0 ? trf("Taken away: %zu", now.removed) : trf("Planted: %zu", now.planted)).c_str());
    } else if (!last_result_.empty()) {
        ui::wrapped_text(last_result_.c_str());
    }
    ui::wrapped_hint(trf("On the map: %zu", count_).c_str());
    if (const auto count = unsaved(); count > 0) ui::wrapped_hint(trf("%zu tiles changed and not saved (Ctrl+S saves them with the scenes).", count).c_str());
    ImGui::End();
}

void FillTools::rename_files(
    const std::function<std::vector<std::optional<std::string>>(const ScatterField::TileKey*, const std::vector<project::Reference>&)>& names) {
    field_.rename_files([&](const ScatterField::TileKey& tile, const std::vector<project::Reference>& references) { return names(&tile, references); });
    std::vector<std::string*> models;
    for (auto& model : brush_.models) models.push_back(&model.file);
    models.push_back(&row_.model);
    for (auto& thing : platforms_.next.things) models.push_back(&thing.model.path);
    std::vector<project::Reference> references;
    for (std::uint32_t i = 0; i < models.size(); ++i) references.push_back({.text = *models[i], .look = scene::prefab_file(*models[i]) ? project::LookIn::content : project::LookIn::shapes, .what = "fill", .nth = i});
    const auto now = names(nullptr, references);
    for (std::size_t i = 0; i < models.size() && i < now.size(); ++i)
        if (now[i]) *models[i] = *now[i];
}

std::function<void()> cancel_what_begins(World& world, TerrainTools& terrain, FillTools& fill) {
    const bool planting = fill.field().stroking(), ground = terrain.stroking(), preview = terrain.previewing(), step = world.stepping();
    const bool drawing = fill.drawing();
    return [&world, &terrain, &fill, planting, ground, preview, step, drawing] {
        if (!drawing) {
            fill.roads().drop();
            fill.platforms().drop();
            fill.fences().drop();
            terrain.drop_ground();
        }
        if (!planting) fill.field().cancel();
        if (!ground) terrain.cancel_stroke();
        if (!preview) terrain.cancel_heightmap();
        if (!step && world.stepping()) world.cancel();
        world.set_step_prefix({});
    };
}

// MCP

void FillTools::add_tools(mcp::Endpoint& endpoint) {
    roads_.add_tools(endpoint);
    platforms_.add_tools(endpoint);
    fences_.add_tools(endpoint);
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto off = [this]() -> std::optional<mcp::ToolResult> {
        if (!frame_.world || !frame_.world->active()) return mcp::text_result("the live world is off: open the project whose built route the game shows", true);
        if (frame_.world->stepping() || field_.stroking()) return mcp::text_result("a gesture is under way in the editor: try again", true);
        return std::nullopt;
    };

    endpoint.add_tool({
        .name = "scatter_state",
        .title = "What the scatter brush planted",
        .description = "The scattered instances of the project (docs/editor.md, stage 8): how many there are, the tiles that have "
                       "them, how many tiles are not saved, and the Fill window's brush. With tile_x and tile_z: that tile's models "
                       "and how many instances each has.",
        .input_schema = object_schema({{"tile_x", typed_schema("integer", "A tile to tell more of.")}, {"tile_z", typed_schema("integer", "A tile to tell more of.")}}, {}),
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!frame_.world || !frame_.world->active())
                    return reply(mcp::text_result("the live world is off: open the project whose built route the game shows", true));
                std::vector<json5::Value> tiles;
                for (const auto& [x, z] : field_.tiles())
                    tiles.push_back(mcp::object_value({{"tile_x", mcp::number_value(x)}, {"tile_z", mcp::number_value(z)}}));
                auto value = mcp::object_value({{"count", mcp::number_value(static_cast<double>(field_.count()))},
                                                {"tiles", mcp::array_value(std::move(tiles))},
                                                {"unsaved", mcp::number_value(static_cast<double>(field_.unsaved()))},
                                                {"brush", brush_value(brush_)}});
                const auto* x = args.find("tile_x");
                const auto* z = args.find("tile_z");
                if (x && z && x->is_number() && z->is_number()) {
                    std::vector<json5::Value> models;
                    std::size_t count = 0;
                    if (const auto* tile = field_.tile(static_cast<std::int32_t>(x->number), static_cast<std::int32_t>(z->number))) {
                        std::vector<std::size_t> each(tile->models.size(), 0);
                        for (const auto& instance : tile->instances)
                            if (instance.model < each.size()) ++each[instance.model];
                        for (std::size_t m = 0; m < each.size(); ++m)
                            if (each[m] > 0)
                                models.push_back(mcp::object_value({{"model", mcp::string_value(tile->models[m])},
                                                                    {"count", mcp::number_value(static_cast<double>(each[m]))}}));
                        count = tile->instances.size();
                    }
                    mcp::set_member(value, "tile", mcp::object_value({{"count", mcp::number_value(static_cast<double>(count))},
                                                                      {"models", mcp::array_value(std::move(models))}}));
                }
                reply(mcp::text_result(json5::write(value, {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "scatter_stroke",
        .title = "A stroke of the scatter brush",
        .description = "One stroke of the scatter brush (docs/editor.md, stage 8) along route places, one step of the undo (\"MCP: "
                       "...\"): circles of `radius` m planted with a mix of models, `density` instances on 100 square metres where "
                       "it is thickest. models: [{model, share}] (a model as a scene's Model names it: a shape of the route's or "
                       "GLOBAL's SHAPES by its bare name, another by its path). Where an instance goes follows from the seed and "
                       "the place alone: the same seed gives the same forest, painting over it again adds nothing. Nothing is "
                       "planted within track_clearance m of a track's axis or along a platform, on ground steeper than max_slope "
                       "degrees, outside height_min..height_max (with limit_heights), or off the ground. erase: the instances of "
                       "the models inside the circles are taken away instead (every model with none given). Settings left out: "
                       "the Fill window's. A stroke plants 100000 at most (full: true in the answer). The instances are kept "
                       "in the project's Scatter folder, not in the scenes: objects_history save writes them.",
        .input_schema = object_schema({{"points", typed_schema("array", "Route places, each {tile_x, tile_z, x, z}: x metres east and z north of the tile's centre.")},
                                       {"models", typed_schema("array", "The mix: [{model, share}].")},
                                       {"radius", typed_schema("number", "Metres.")},
                                       {"density", typed_schema("number", "Instances on 100 square metres.")},
                                       {"erase", typed_schema("boolean", "Take away instead of planting.")},
                                       {"seed", typed_schema("integer", "The seed.")},
                                       {"random_turn", typed_schema("boolean", "Each turned its own way.")},
                                       {"size_min", typed_schema("number", "The least size (1: the model's own).")},
                                       {"size_max", typed_schema("number", "The greatest size.")},
                                       {"lean", typed_schema("boolean", "Leaning with the slope.")},
                                       {"max_slope", typed_schema("number", "Degrees: steeper ground stays bare.")},
                                       {"limit_heights", typed_schema("boolean", "Only between height_min and height_max.")},
                                       {"height_min", typed_schema("number", "Metres.")},
                                       {"height_max", typed_schema("number", "Metres.")},
                                       {"track_clearance", typed_schema("number", "Metres from a track's axis, 0..50.")},
                                       {"clearings", typed_schema("number", "0: even; 1: thickets and wide clearings.")}},
                                      {"points"}),
        .changes = true,
        .call =
            [this, off](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                const auto* points = args.find("points");
                std::vector<RoutePoint> path;
                if (points && points->is_array())
                    for (const auto& item : points->items)
                        if (const auto point = point_from(item)) path.push_back(*point);
                        else return reply(mcp::text_result("points: each {tile_x, tile_z, x, z}, on the map", true));
                if (path.empty()) return reply(mcp::text_result("points: at least one {tile_x, tile_z, x, z}", true));
                auto brush = brush_from(args, brush_);
                // The window's eraser is the window's: a stroke plants unless told.
                brush.erase = bool_of(args.find("erase"), false);
                if (const auto* low = args.find("height_min"), *high = args.find("height_max"); (low || high) && !args.find("limit_heights")) {
                    brush.limit_heights = true;
                    if (!low) brush.height_min = -1e9;
                    if (!high) brush.height_max = 1e9;
                }
                if (!brush.erase && brush.models.empty()) return reply(mcp::text_result("models: the mix is empty (give [{model, share}])", true));
                frame_.world->set_step_prefix("MCP: ");
                const auto result = field_.stroke(brush, path, brush.erase ? tr("Scatter eraser") : tr("Scatter brush"));
                frame_.world->set_step_prefix({});
                count_frame_ = -1000;
                preview_key_.clear();
                if (!result.error.empty() && !result.changed()) return reply(mcp::text_result(result.error, true));
                auto value = mcp::object_value({{"planted", mcp::number_value(static_cast<double>(result.planted))},
                                                {"removed", mcp::number_value(static_cast<double>(result.removed))},
                                                {"tiles", mcp::number_value(static_cast<double>(result.tiles))},
                                                {"count", mcp::number_value(static_cast<double>(field_.count()))}});
                if (result.full) mcp::set_member(value, "full", mcp::boolean_value(true));
                if (!result.error.empty()) mcp::set_member(value, "warning", mcp::string_value(result.error));
                reply(mcp::text_result(json5::write(value, {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "scatter_preview",
        .title = "What the scatter brush would plant",
        .description = "What a press of the scatter brush at a route place would plant now (nothing changes): how many instances, "
                       "by model. The brush's circle and the instances' dots are shown there in the Edit picture for a few seconds "
                       "with the Fill tool chosen (a snapshot has them). Settings as scatter_stroke's; those left out: the Fill "
                       "window's. keep true: the settings given become the Fill window's.",
        .input_schema = object_schema({{"tile_x", typed_schema("integer", "The place's tile.")},
                                       {"tile_z", typed_schema("integer", "The place's tile.")},
                                       {"x", typed_schema("number", "Metres east of the tile's centre.")},
                                       {"z", typed_schema("number", "Metres north of the tile's centre.")},
                                       {"models", typed_schema("array", "The mix: [{model, share}].")},
                                       {"radius", typed_schema("number", "Metres.")},
                                       {"density", typed_schema("number", "Instances on 100 square metres.")},
                                       {"seed", typed_schema("integer", "The seed.")},
                                       {"keep", typed_schema("boolean", "The settings given become the Fill window's.")}},
                                      {"tile_x", "tile_z", "x", "z"}),
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!frame_.world || !frame_.world->active())
                    return reply(mcp::text_result("the live world is off: open the project whose built route the game shows", true));
                const auto point = point_from(args);
                if (!point) return reply(mcp::text_result("the place: tile_x, tile_z, x, z", true));
                auto brush = brush_from(args, brush_);
                brush.erase = false;
                if (bool_of(args.find("keep"), false)) {
                    brush_ = brush;
                    mode_ = FillMode::brush;
                }
                const auto spots = field_.preview(brush, *point, 1000000);
                std::vector<std::size_t> each(brush.models.size(), 0);
                for (const auto& spot : spots)
                    if (spot.model < each.size()) ++each[spot.model];
                std::vector<json5::Value> models;
                for (std::size_t m = 0; m < each.size(); ++m)
                    models.push_back(mcp::object_value({{"model", mcp::string_value(brush.models[m].file)}, {"count", mcp::number_value(static_cast<double>(each[m]))}}));
                // Shown in the picture for a while.
                shown_cursor_ = route_position(*point, ground(*point).value_or(0.0));
                shown_until_ = ImGui::GetFrameCount() + shown_frames;
                shown_brush_ = brush;
                preview_key_.clear();
                reply(mcp::text_result(json5::write(mcp::object_value({{"would_plant", mcp::number_value(static_cast<double>(spots.size()))},
                                                                         {"models", mcp::array_value(std::move(models))}}),
                                                    {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "row_place",
        .title = "A row of objects",
        .description = "A row of objects (docs/editor.md, stage 8): one model every `step` metres along the track or along a line, "
                       "one step of the undo (\"MCP: ...\"). along \"track\": points are two places, the row's start and its end, "
                       "each taken to the track's place nearest it (within 30 m); the row follows the track between them across the "
                       "joints, through switches the straighter way. along \"line\": points are the line's corners (two at least). "
                       "offset: metres aside of the track's axis or the line; side: right or left of the way the row runs, or both; "
                       "follow (true unless told): each turned along the run, those on the left turned round (both sides face the "
                       "run); turn: degrees more (without follow all look that way, 0 north). Each stands on the ground under it "
                       "(at the track's or the point's height where there is none). preview true: nothing is placed; the row is "
                       "shown in the Edit picture as after the clicks (the Fill tool's Row; Enter there places it) and the answer "
                       "says what it would place. Settings left out: the Fill window's. A row has 5000 objects at most (full: true). "
                       "The objects placed are plain objects of their tiles' scenes, chosen when placed.",
        .input_schema = object_schema({{"points", typed_schema("array", "Route places, each {tile_x, tile_z, x, z} (y: its height where there is no ground).")},
                                       {"model", typed_schema("string", "The model, as a scene's Model names it, or a prefab's file (Prefabs/....prefab.json5).")},
                                       {"along", mcp::enum_schema({"track", "line"}, "Along the track or a line through the points.")},
                                       {"step", typed_schema("number", "Metres between the objects.")},
                                       {"offset", typed_schema("number", "Metres aside of the track's axis or the line.")},
                                       {"side", mcp::enum_schema({"left", "right", "both"}, "Of the way the row runs.")},
                                       {"follow", typed_schema("boolean", "Turned along the run.")},
                                       {"turn", typed_schema("number", "Degrees more.")},
                                       {"preview", typed_schema("boolean", "Shown, not placed.")}},
                                      {"points"}),
        .changes = true,
        .call =
            [this, off](const json5::Value& args, const mcp::Reply& reply) {
                if (!frame_.world || !frame_.world->active())
                    return reply(mcp::text_result("the live world is off: open the project whose built route the game shows", true));
                const auto settings = row_from(args, row_);
                std::vector<glm::dvec3> path;
                if (const auto* points = args.find("points"); points && points->is_array())
                    for (const auto& item : points->items)
                        if (const auto point = point_from(item))
                            path.push_back({point->x, number_of(item.find("y"), ground(*point).value_or(0.0)), point->z});
                        else return reply(mcp::text_result("points: each {tile_x, tile_z, x, z}, on the map", true));
                if (path.size() < 2) return reply(mcp::text_result("points: two at least, each {tile_x, tile_z, x, z}", true));
                const auto plan = plan_row(settings, path);
                if (!plan.error.empty()) return reply(mcp::text_result(plan.error, true));
                const bool preview = bool_of(args.find("preview"), false);
                auto value = mcp::object_value({{preview ? "would_place" : "placed", mcp::number_value(static_cast<double>(plan.spots.size()))},
                                                {"length", mcp::number_value(plan.length)}});
                if (plan.full) mcp::set_member(value, "full", mcp::boolean_value(true));
                if (preview) {
                    // In the picture as after the clicks.
                    mode_ = FillMode::row;
                    row_ = settings;
                    row_reset();
                    if (settings.along == RowAlong::line) {
                        row_points_ = path;
                    } else if (const auto start = track::nearest_track_place(track_index(), path[0], row_track_reach)) {
                        row_start_ = track::TrackSpot{start->track, start->path, start->distance};
                        row_run_ = track_run(*frame_.world->scene(SceneKey::track_scene()), frame_.world->track_pieces(), *row_start_);
                        if (const auto end = row_run_.nearest({path[1].x, path[1].z})) row_end_ = end->first;
                    }
                    return reply(mcp::text_result(json5::write(value, {.strict = true})));
                }
                if (auto refused = off()) return reply(std::move(*refused));
                frame_.world->set_step_prefix("MCP: ");
                std::string error;
                const auto made = place_row(*frame_.world, plan, settings, tr("Row of objects"), error);
                frame_.world->set_step_prefix({});
                if (made.empty()) return reply(mcp::text_result(error, true));
                reply(mcp::text_result(json5::write(value, {.strict = true})));
            },
    });
}

} // namespace openrts::editor
