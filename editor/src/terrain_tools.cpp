// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "terrain_tools.hpp"

#include "field_ui.hpp"
#include "slow_copy.hpp"
#include "terrain_geodata.hpp"

#include <openrts/assets/height_field.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/terrain.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/project/files.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>

namespace openrts::editor {

namespace fs = std::filesystem;
namespace json5 = core::json5;
using ui::tr;
using ui::trf;

namespace {

constexpr double tile_size = formats::route_tile_size;
// An object's root this near the ground before the edit stands on it: it
// follows the ground (a bridge's deck above a valley does not).
constexpr double on_ground = 1.5;

[[nodiscard]] double number_of(const json5::Value* value, const double otherwise) {
    return value && value->is_number() ? value->number : otherwise;
}
[[nodiscard]] bool bool_of(const json5::Value* value, const bool otherwise) {
    return value && value->is_boolean() ? value->boolean : otherwise;
}
[[nodiscard]] std::string string_of(const json5::Value* value, std::string otherwise = {}) {
    return value && value->is_string() ? value->string : std::move(otherwise);
}

[[nodiscard]] RoutePoint point_of(const formats::RoutePosition& place) {
    return route_point(place);
}

// A route place from MCP's {tile_x, tile_z, x, z}.
[[nodiscard]] std::optional<RoutePoint> point_from(const json5::Value& value) {
    if (!value.is_object()) return std::nullopt;
    for (const char* needed : {"tile_x", "tile_z", "x", "z"})
        if (const auto* v = value.find(needed); !v || !v->is_number()) return std::nullopt;
    return RoutePoint{number_of(value.find("tile_x"), 0) * tile_size + number_of(value.find("x"), 0),
                      number_of(value.find("tile_z"), 0) * tile_size + number_of(value.find("z"), 0)};
}

[[nodiscard]] json5::Value place_value(const RoutePoint& point) {
    const auto place = route_position(point);
    return mcp::object_value({{"tile_x", mcp::number_value(place.tile_x)},
                              {"tile_z", mcp::number_value(place.tile_z)},
                              {"x", mcp::number_value(place.x)},
                              {"z", mcp::number_value(place.z)}});
}

// The brush's colour in the picture: what it does.
[[nodiscard]] glm::vec4 brush_colour(const BrushKind kind, const bool invert) {
    switch (kind) {
    case BrushKind::raise: return invert ? glm::vec4{1.0f, 0.55f, 0.25f, 1.0f} : glm::vec4{0.35f, 0.75f, 1.0f, 1.0f};
    case BrushKind::lower: return invert ? glm::vec4{0.35f, 0.75f, 1.0f, 1.0f} : glm::vec4{1.0f, 0.55f, 0.25f, 1.0f};
    case BrushKind::smooth: return {0.75f, 0.9f, 1.0f, 1.0f};
    case BrushKind::flatten:
    case BrushKind::set_height: return {1.0f, 0.9f, 0.35f, 1.0f};
    case BrushKind::noise: return {0.8f, 0.6f, 1.0f, 1.0f};
    case BrushKind::ramp: return {1.0f, 0.8f, 0.5f, 1.0f};
    case BrushKind::paint: return invert ? glm::vec4{1.0f, 0.6f, 0.6f, 1.0f} : glm::vec4{0.45f, 1.0f, 0.5f, 1.0f};
    case BrushKind::holes: return invert ? glm::vec4{0.6f, 1.0f, 0.6f, 1.0f} : glm::vec4{1.0f, 0.3f, 0.3f, 1.0f};
    }
    return glm::vec4{1.0f};
}


// A file named by MCP or typed: as it is when absolute, else in the project.
[[nodiscard]] fs::path project_file(const project::Project* project, const std::string& text) {
    auto path = core::utf8_path(text);
    if (path.is_relative() && project) path = project->root / path;
    return path;
}

// A label on its own row, then the item the whole width (a narrow window
// keeps it inside its edge).
void row_label(const char* label) {
    ui::wrapped_text(label);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

bool float_row(const char* label, const char* id, float& value, const float low, const float high, const char* format, const bool logarithmic = false) {
    row_label(label);
    return ImGui::SliderFloat(id, &value, low, high, format, logarithmic ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None);
}

bool double_row(const char* label, const char* id, double& value, const double step, const char* format) {
    row_label(label);
    return ImGui::InputDouble(id, &value, step, step * 10.0, format);
}

// The tile a route point is on.
[[nodiscard]] TerrainKey tile_of(const double x, const double z) {
    return {static_cast<std::int32_t>(std::floor((x + tile_size * 0.5) / tile_size)), static_cast<std::int32_t>(std::floor((z + tile_size * 0.5) / tile_size))};
}

// Whether a segment (route metres, in plan) meets a rectangle, its edges in.
[[nodiscard]] bool segment_meets(const double x0, const double z0, const double x1, const double z1, const RouteArea& area) {
    double t0 = 0.0, t1 = 1.0;
    const auto clip = [&](const double p, const double q) {
        if (p == 0.0) return q >= 0.0;
        const double r = q / p;
        if (p < 0.0) {
            if (r > t1) return false;
            t0 = (std::max)(t0, r);
        } else {
            if (r < t0) return false;
            t1 = (std::min)(t1, r);
        }
        return true;
    };
    const double dx = x1 - x0, dz = z1 - z0;
    return clip(-dx, x0 - area.west) && clip(dx, area.east - x0) && clip(-dz, z0 - area.south) && clip(dz, area.north - z0);
}

// A tile's square on the route.
[[nodiscard]] RouteArea tile_area(const std::int32_t tile_x, const std::int32_t tile_z) {
    return {tile_x * tile_size - tile_size * 0.5, tile_z * tile_size - tile_size * 0.5, tile_x * tile_size + tile_size * 0.5,
            tile_z * tile_size + tile_size * 0.5};
}

constexpr ImU32 colour_grid = IM_COL32(120, 200, 255, 150);
constexpr ImU32 colour_square = IM_COL32(120, 200, 255, 80);
constexpr ImU32 colour_marked = IM_COL32(90, 230, 110, 110);
constexpr ImU32 colour_removable = IM_COL32(90, 230, 110, 240);
constexpr ImU32 colour_kept = IM_COL32(255, 80, 70, 240);

// The mode buttons' names.
constexpr const char* mode_names[] = {"Brushes", "Add ground", "Remove a tile", "Real relief (click the tiles)"};

} // namespace

// What the Import part of the window holds (typed, kept between frames).
struct TerrainTools::ImportUi {
    char file[1024]{};
    char mask[1024]{};
    HeightmapSettings settings;
    int width = 0, height = 0;
    int corner_tile_x = 0, corner_tile_z = 0;
    double corner_x = -1024.0, corner_z = 1024.0;
    bool make_tiles = true;
};

TerrainTools::TerrainTools() : ui_(std::make_unique<ImportUi>()), geo_(std::make_unique<GeoState>()) {
    tiles_.set_source([this](const std::int32_t x, const std::int32_t z) { return load_tile(x, z); });
}

TerrainTools::~TerrainTools() = default;

// The tiles

void TerrainTools::update(const TerrainFrame& frame) {
    frame_ = frame;
    attach();
    // The tool changed (or the tab) during a stroke: it ends there; squares
    // being marked are dropped.
    if (edit_ && (frame_.tool != Tool::terrain || frame_.tab != Tab::edit)) end_stroke();
    if (marking_ && (frame_.tool != Tool::terrain || frame_.tab != Tab::edit || mode_ != TerrainMode::add_tiles)) {
        marking_ = false;
        marked_.clear();
    }
    // Relief from geodata: a load finished shown.
    geodata_poll();
    update_covers();
}

// The covers

void TerrainTools::update_covers() {
    if (frame_.project && used_covers_of_ != tiles_.edits()) {
        used_covers_of_ = tiles_.edits();
        std::set<std::string> used;
        if (const auto& ground = frame_.project->new_ground.material; !ground.empty()) used.insert(ground);
        for (const auto& [x, z] : tiles_.keys())
            if (const auto* tile = tiles_.loaded(x, z))
                for (const auto& layer : tile->layers) used.insert(layer.material);
        used_covers_.assign(used.begin(), used.end());
    }
    covers_.update({.project = frame_.project, .bridge = frame_.bridge, .world = frame_.world, .files_version = frame_.files_version, .build = frame_.build, .used = used_covers_});
    if (const auto news = covers_.take_news(); !news.empty()) ui::look::toast(ui::look::Icon::terrain, news, ui::look::Tone::good, 4.0f, "ground_covers");
    // The brush paints with something there is: the first cover, not with
    // another project's.
    if (frame_.tool == Tool::terrain && brush_.kind == BrushKind::paint && !edit_ && covers_.listed() && !covers_.all() && !covers_.items().empty()
        && !covers_.find(brush_.layer.material)) {
        std::error_code ec;
        const auto file = frame_.project->content() / core::utf8_path(brush_.layer.material);
        if (brush_.layer.material.empty() || !fs::is_regular_file(file, ec)) choose_cover(covers_.items().front().source);
    }
}

float TerrainTools::tiling_of(const std::string& material) {
    const auto folded = core::fold_case(material);
    if (const auto it = tilings_.find(folded); it != tilings_.end()) return it->second;
    for (const auto& [x, z] : tiles_.keys())
        if (const auto* tile = tiles_.loaded(x, z))
            for (const auto& layer : tile->layers)
                if (core::fold_case(layer.material) == folded) return layer.tiling;
    if (frame_.project && core::fold_case(frame_.project->new_ground.material) == folded) return static_cast<float>(frame_.project->new_ground.tiling);
    return 4.0f;
}

void TerrainTools::choose_cover(const std::string& material) {
    brush_.layer = {.material = material, .tiling = tiling_of(material)};
}

bool TerrainTools::take_files(const std::string_view window, const std::vector<fs::path>& files) {
    const bool painting = frame_.tool == Tool::terrain && mode_ == TerrainMode::brushes && brush_.kind == BrushKind::paint;
    if (!frame_.project || std::none_of(files.begin(), files.end(), &GroundCovers::picture_file)) return false;
    if (window.find("###editor_terrain") == std::string_view::npos && !(painting && window.find("###editor_edit") != std::string_view::npos)) return false;
    std::string error;
    const auto first = covers_.bring(files, false, error);
    last_result_ = error;
    if (first.empty()) return true;
    choose_cover(first);
    set_mode(TerrainMode::brushes);
    brush_.kind = BrushKind::paint;
    return true;
}

std::optional<TerrainKey> TerrainTools::tile_in_view() {
    if (!frame_.world || !frame_.world->active() || !frame_.frame || !frame_.frame->edit_camera.valid) return std::nullopt;
    const auto& camera = frame_.frame->edit_camera;
    const glm::dvec3 origin{camera.origin.tile_x * tile_size + camera.origin.x, camera.origin.y, camera.origin.tile_z * tile_size + camera.origin.z};
    const glm::dvec3 eye = origin + glm::dvec3(glm::vec3(glm::inverse(camera.view)[3]));
    constexpr double in_sight = 1500.0;
    if (frame_.bridge && frame_.bridge->ground_under)
        if (const auto hit = frame_.bridge->ground_under(0.5f, 0.5f)) {
            const auto at = point_of(hit->place);
            if (std::hypot(at.x - eye.x, at.z - eye.z) < in_sight) return tile_of(at.x, at.z);
        }
    const auto over = tile_of(eye.x, eye.z);
    return has_ground(over.first, over.second) ? std::optional(over) : std::nullopt;
}

StrokeResult TerrainTools::fill_tile(const std::int32_t tile_x, const std::int32_t tile_z, const assets::TerrainLayer& layer) {
    StrokeResult result;
    if (edit_ || import_ || (frame_.world && frame_.world->stepping())) {
        result.error = tr("Something else is being changed (a stroke, a heightmap shown): finish it first.");
        return result;
    }
    if (layer.material.empty()) {
        result.error = tr("Choose a cover first.");
        return result;
    }
    if (tiles_.shared(tile_x, tile_z) == nullptr) {
        result.error = tiles_.files_kept(tile_x, tile_z) ? trf("Tile %d, %d is left alone: its file is there and was not read.", tile_x, tile_z)
                                                         : trf("Tile %d, %d: no ground of the project or the route here.", tile_x, tile_z);
        return result;
    }
    BrushSettings brush;
    brush.kind = BrushKind::paint;
    brush.layer = layer;
    auto edit = std::make_unique<TerrainEdit>(tiles_, brush);
    std::string error;
    (void)edit->fill_tile(tile_x, tile_z, layer, error);
    result = finish(std::move(edit), false, tr("Fill the tile"));
    result.error = error;
    return result;
}

void TerrainTools::attach() {
    const bool active = frame_.world && frame_.world->active() && frame_.project;
    const std::string key = active ? core::path_text(frame_.project->root) : std::string();
    const void* route = active && frame_.frame ? frame_.frame->route_content.get() : nullptr;
    if (key == attached_ && route == attached_route_) return;
    // Not in the middle of an edit (its tiles are held): the next frame.
    if (key == attached_ && (edit_ || import_ || tried_)) return;
    // Another project (or none): its tiles forgotten, the preview dropped.
    if (key != attached_) {
        if (edit_) cancel_stroke();
        if (import_) cancel_heightmap();
        drop_ground();
        tiles_.clear();
        shown_at_.reset();
        height_taken_ = false;
        height_typed_ = false;
        restored_pending_.clear();
        geodata_forget();
    } else {
        // The same project, the route read again (built): the tiles not
        // changed read again when next asked.
        for (const auto& [x, z] : tiles_.keys()) tiles_.forget(x, z);
        for (const auto& [x, z] : tiles_.all_kept()) tiles_.forget(x, z);
    }
    attached_ = key;
    attached_route_ = route;
    msts_vfs_.reset();
    msts_field_.reset();
    // The files read again: where ground is, what is on the tiles.
    files_ground_.clear();
    contents_seen_.reset();
    track_tiles_.clear();
    track_tiles_revision_ = ~std::uint64_t{0};
    track_tiles_of_route_ = false;
    marking_ = false;
    marked_.clear();
    usual_ground_.reset();
    trash_.reset();
    // The project's new ground's height, when it keeps one.
    if (active && frame_.project->new_ground.height && !height_typed_) {
        new_tile_height = *frame_.project->new_ground.height;
        height_taken_ = true;
    }
    // Tiles put back from the trash that needed the route built again (an
    // MSTS tile alone): shown now that it is.
    if (route)
        for (auto it = restored_pending_.begin(); it != restored_pending_.end();) {
            if (tiles_.shared(it->first, it->second)) {
                push_change({.tile = *it, .whole = true});
                it = restored_pending_.erase(it);
            } else {
                ++it;
            }
        }
}

// A tile from the project's Terrain sources, else made of the route's MSTS
// tile (it becomes the project's own when saved), else none.
std::shared_ptr<assets::TerrainTile> TerrainTools::load_tile(const std::int32_t tile_x, const std::int32_t tile_z) {
    if (!frame_.project) return nullptr;
    const auto name = std::to_string(tile_x) + "_" + std::to_string(tile_z) + ".terrain.json5";
    const auto folder = frame_.project->terrain();
    const auto description = project::read_file_text(folder / core::utf8_path(name));
    if (description.unreadable()) {
        // Never the MSTS ground in its place: an edit of that would be saved over it.
        std::fprintf(stderr, "%s\n",
                     trf("%s is there but cannot be read: does another program hold it? Nothing is written over it. Open the project again.",
                         ("Terrain/" + name).c_str())
                         .c_str());
        tiles_.keep_files(tile_x, tile_z);
        return nullptr;
    }
    if (description.text) {
        auto imported = assets::import_terrain_tile(*description.text, name, [&](const std::string_view file) {
            return project::read_file_text(folder / core::utf8_path(file)).text;
        });
        if (!imported.ok()) {
            std::fprintf(stderr, "%s\n", trf("Terrain/%s: %s", name.c_str(), imported.error.c_str()).c_str());
            tiles_.keep_files(tile_x, tile_z);
            return nullptr;
        }
        return std::make_shared<assets::TerrainTile>(std::move(imported.tile));
    }
    // The route's MSTS ground under it.
    if (!frame_.bridge || !frame_.bridge->vfs || !frame_.frame || !frame_.frame->route_content) return nullptr;
    if (!msts_vfs_) msts_vfs_ = frame_.bridge->vfs();
    if (!msts_vfs_) return nullptr;
    const auto tiles = frame_.frame->route_content->route().resolve(std::string_view("TILES"));
    if (!tiles) return nullptr;
    const auto msts = formats::load_terrain_tile(*msts_vfs_, *tiles, tile_x, tile_z);
    if (!msts.ok()) return nullptr;
    if (!msts_field_) msts_field_ = std::make_unique<assets::HeightField>(assets::HeightField::msts_tiles(*msts_vfs_, *tiles));
    auto tile = assets::terrain_tile_from_msts(*msts_field_, msts);
    if (tile.heights.empty()) return nullptr;
    tile.tile_x = tile_x;
    tile.tile_z = tile_z;
    return std::make_shared<assets::TerrainTile>(std::move(tile));
}

void TerrainTools::push_change(const TerrainChange& change) {
    TerrainUpdate update{.tile_x = change.tile.first, .tile_z = change.tile.second};
    if (!change.removed) {
        update.tile = tiles_.shared(change.tile.first, change.tile.second);
        if (!update.tile) return;
    }
    update.whole = change.whole || change.removed;
    update.heights = change.heights;
    update.cells = change.cells;
    update.row0 = change.row0;
    update.column0 = change.column0;
    update.rows = change.rows;
    update.columns = change.columns;
    // A tile's whole after its parts: the parts dropped.
    if (update.whole)
        std::erase_if(updates_, [&](const TerrainUpdate& u) { return u.tile_x == update.tile_x && u.tile_z == update.tile_z; });
    updates_.push_back(std::move(update));
}

void TerrainTools::take_changes(TerrainEdit& edit) {
    for (const auto& change : edit.take_changes()) push_change(change);
}

std::vector<TerrainUpdate> TerrainTools::take_updates() {
    return std::exchange(updates_, {});
}

std::vector<TerrainUpdate> TerrainTools::edited_updates() {
    std::vector<TerrainUpdate> out;
    for (const auto& [x, z] : tiles_.unsaved()) {
        // A removed tile's: none (the game's route still has it till saved and built).
        TerrainUpdate update{.tile_x = x, .tile_z = z, .whole = true};
        if (tiles_.held(x, z).value_or(false)) update.tile = tiles_.shared(x, z);
        out.push_back(std::move(update));
    }
    return out;
}

std::size_t TerrainTools::unsaved() const {
    return tiles_.unsaved().size();
}

// The project's MSTS tiles (Content/TILES, as the converter copied them), none without.
fs::path TerrainTools::msts_tiles_folder() const {
    if (!frame_.project) return {};
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(frame_.project->content(), ec))
        if (entry.is_directory(ec) && core::fold_case(core::path_text(entry.path().filename())) == "tiles") return entry.path();
    return {};
}

bool TerrainTools::save(std::string& error) {
    if (!frame_.project) return true;
    if (tiles_.unsaved().empty()) return true;
    const bool ok = tiles_.save(frame_.project->terrain(), error, msts_tiles_folder(), frame_.project->root);
    // Where ground is: the files read again; the trash too.
    files_ground_.clear();
    trash_.reset();
    usual_ground_.reset();
    return ok;
}

// The autosave (docs/editor.md, "Autosave")

namespace {

const std::string terrain_kind = "terrain";

std::string tile_name(const TerrainKey& key) { return std::to_string(key.first) + "_" + std::to_string(key.second); }

// All of a tile but its samples and its cells (a few numbers and names).
assets::TerrainTile without_samples(const assets::TerrainTile& tile) {
    // Every member named: a new one is not forgotten here.
    const auto& [tile_x, tile_z, floor, step, heights, holes, layers, weights, water, patch_shaders, patches_per_side, patches, min_max] = tile;
    (void)heights, (void)holes, (void)weights, (void)min_max;
    assets::TerrainTile out;
    out.tile_x = tile_x;
    out.tile_z = tile_z;
    out.floor = floor;
    out.step = step;
    out.layers = layers;
    out.water = water;
    out.patch_shaders = patch_shaders;
    out.patches_per_side = patches_per_side;
    out.patches = patches;
    return out;
}

json5::Value yes() {
    json5::Value value;
    value.kind = json5::Kind::boolean;
    value.boolean = true;
    return value;
}

} // namespace

void TerrainTools::unsaved_parts(std::vector<UnsavedPart>& out) const {
    if (!frame_.project) return;
    for (const auto& key : tiles_.unsaved()) {
        if (tiles_.files_kept(key.first, key.second)) continue; // save() does not write over them either
        UnsavedPart part{.unit = {terrain_kind, tile_name(key)}, .version = tiles_.version(key)};
        if (const bool cleared = tiles_.files_removed(key.first, key.second), back = tiles_.to_come_back(key); cleared || back) {
            part.note.kind = json5::Kind::object;
            part.note.members.emplace_back(cleared ? "cleared" : "put_back", yes());
            if (const auto trash = tiles_.trashed(key); !trash.empty())
                part.note.members.emplace_back("trash", mcp::string_value(core::path_text(trash.filename())));
        }
        out.push_back(std::move(part));
    }
}

project::AutosaveStore::Make TerrainTools::unsaved_files(const UnsavedPart& part, const Until until) {
    const auto parsed = assets::terrain_tile_of(part.unit.name + ".terrain.json5");
    if (!frame_.project || !parsed) return {};
    const TerrainKey key = *parsed;
    const auto* tile = tiles_.loaded(key.first, key.second);
    if (!tile) {
        // Its files as they are there now.
        std::vector<project::AutosaveFile> files;
        for (const auto& file : tiles_.files_going(key, frame_.project->terrain(), msts_tiles_folder())) {
            const auto path = file.lexically_relative(frame_.project->root).generic_u8string();
            files.push_back({.path = {path.begin(), path.end()}, .removed = true});
        }
        return [files = std::move(files)] { return files; };
    }
    const auto version = tiles_.version(key);
    if (!slow_copy_ || slow_copy_->key != key || slow_copy_->version != version)
        slow_copy_ = SlowCopy{key, version, std::make_shared<assets::TerrainTile>(without_samples(*tile))};
    auto& copy = *slow_copy_->tile;
    if (!copy_more(copy.heights, tile->heights, until) || !copy_more(copy.weights[0], tile->weights[0], until)
        || !copy_more(copy.weights[1], tile->weights[1], until) || !copy_more(copy.holes, tile->holes, until))
        return {};
    return [whole = std::shared_ptr<const assets::TerrainTile>(std::exchange(slow_copy_, std::nullopt)->tile), name = part.unit.name] {
        auto sources = assets::terrain_tile_sources(*whole);
        std::vector<project::AutosaveFile> files{{.path = "Terrain/" + name + ".terrain.json5", .bytes = std::move(sources.description)}};
        for (auto& [file, bytes] : sources.files) files.push_back({.path = "Terrain/" + file, .bytes = std::move(bytes)});
        return files;
    };
}

bool TerrainTools::restore(const project::AutosaveCopy& copy, std::string& error) {
    struct Put {
        TerrainKey key;
        std::shared_ptr<assets::TerrainTile> tile; // null: no ground there
        bool cleared = false, back = false;
        std::string trash;
    };
    std::vector<Put> all;
    for (const auto& part : copy.parts) {
        if (part.unit.kind != terrain_kind) continue;
        const auto name = part.unit.name + ".terrain.json5";
        const auto key = assets::terrain_tile_of(name);
        if (!key) continue;
        const auto said = [&](const char* what) {
            const auto* value = part.note.find(what);
            return value && value->is_boolean() && value->boolean;
        };
        const auto* trash = part.note.find("trash");
        Put put{.key = *key, .cleared = said("cleared"), .back = said("put_back"), .trash = trash && trash->is_string() ? trash->string : std::string()};
        const auto file = [&](const std::string_view beside) -> const std::string* {
            for (const auto& one : part.files)
                if (!one.removed && one.path == "Terrain/" + std::string(beside)) return &one.bytes;
            return nullptr;
        };
        if (const auto* description = file(name)) {
            auto imported = assets::import_terrain_tile(*description, name, [&](const std::string_view beside) {
                const auto* bytes = file(beside);
                return bytes ? std::optional(*bytes) : std::nullopt;
            });
            if (!imported.ok()) {
                error = trf("Terrain/%s: %s", name.c_str(), imported.error.c_str());
                return false;
            }
            put.tile = std::make_shared<assets::TerrainTile>(std::move(imported.tile));
            put.tile->tile_x = key->first;
            put.tile->tile_z = key->second;
            assets::update_terrain_min_max(*put.tile);
        }
        all.push_back(std::move(put));
    }
    for (auto& put : all) {
        const auto [x, z] = put.key;
        // The files there now: what a later undo of an edit may come back to is not them.
        (void)tiles_.shared(x, z);
        if (tiles_.files_kept(x, z)) continue;
        if (put.back && !put.trash.empty()) tiles_.remember_trashed(put.key, frame_.project->trash() / core::utf8_path(put.trash));
        const bool ground = put.tile != nullptr;
        if (!ground) tiles_.remove(x, z, put.cleared);
        else if (put.back) tiles_.put_back(std::move(put.tile));
        else tiles_.put(std::move(put.tile), put.cleared);
        (void)tiles_.new_state(x, z);
        push_change({.tile = put.key, .whole = ground, .removed = !ground});
    }
    if (all.empty()) return true;
    files_ground_.clear();
    contents_seen_.reset();
    usual_ground_.reset();
    return true;
}

void TerrainTools::apply_patches(const std::vector<std::string>& patches) {
    for (const auto& change : apply_terrain_patches(tiles_, patches)) push_change(change);
    contents_seen_.reset();
}

// An edit's end: its step, the objects on the ground moved with it.
StrokeResult TerrainTools::finish(std::unique_ptr<TerrainEdit> edit, const bool keep, const std::string& name, const Stays& stays, const bool commit) {
    StrokeResult result;
    auto* world = frame_.world;
    if (!edit) return result;
    take_changes(*edit);
    result.dabs = edit->dabs();
    result.full_tiles = edit->full_tiles();
    // The objects standing on the ground where it changed: their heights
    // before and after (the edit still knows the before).
    struct Move {
        ObjectKey key;
        RoutePose pose;
        double by = 0.0;
    };
    std::vector<Move> moves;
    const auto area = edit->area();
    const bool heights = edit->brush().kind != BrushKind::paint && edit->brush().kind != BrushKind::holes;
    if (keep && area && heights && world && world->active()) {
        const auto west = static_cast<std::int32_t>(std::floor((area->west + tile_size * 0.5) / tile_size));
        const auto east = static_cast<std::int32_t>(std::floor((area->east + tile_size * 0.5) / tile_size));
        const auto south = static_cast<std::int32_t>(std::floor((area->south + tile_size * 0.5) / tile_size));
        const auto north = static_cast<std::int32_t>(std::floor((area->north + tile_size * 0.5) / tile_size));
        for (const auto& scene_key : world->scenes()) {
            if (scene_key.route || scene_key.tile_x < west - 1 || scene_key.tile_x > east + 1 || scene_key.tile_z < south - 1
                || scene_key.tile_z > north + 1)
                continue;
            auto* scene = world->scene(scene_key);
            if (!scene) continue;
            for (auto* root : scene->roots()) {
                const auto key = World::key_of(scene_key, *root);
                const auto pose = world->route_pose(key);
                if (!pose) continue;
                const RoutePoint at{pose->tile_x * tile_size + pose->position.x, pose->tile_z * tile_size + pose->position.z};
                if (at.x < area->west || at.x > area->east || at.z < area->south || at.z > area->north) continue;
                const auto before = edit->height_before(at);
                const auto after = edit->ground_at(at);
                if (!before || !after || std::abs(pose->position.y - *before) > on_ground || std::abs(*after - *before) < 0.001) continue;
                if (!world->why_fixed(key).empty() || world->model_lamp(key) || (stays && stays(key, at))) {
                    ++result.objects_fixed;
                    continue;
                }
                moves.push_back({key, *pose, *after - *before});
            }
        }
    }
    auto step = edit->finish();
    take_changes(*edit);
    edit.reset();
    if (step.empty()) {
        if (commit && world && world->stepping()) world->cancel();
        return result;
    }
    result.changed = true;
    result.tiles = step.before.size();
    if (!world || !world->active()) return result;
    auto shared = std::make_shared<const TerrainEdit::Step>(std::move(step));
    world->add_to_step([this, shared] { apply_patches(shared->before); }, [this, shared] { apply_patches(shared->after); }, shared->bytes());
    for (auto& move : moves) {
        world->touch(move.key);
        move.pose.position.y += move.by;
        world->set_route_pose(move.key, move.pose);
        ++result.objects_moved;
    }
    if (!commit) return result; // (a part of the step under way)
    // Geodata in a project with no ground: the route's start in the same step.
    if (geo_->before_commit) std::exchange(geo_->before_commit, {})();
    world->commit(name);
    return result;
}

// The mouse's strokes

bool TerrainTools::press(const BrushSettings& brush, const RoutePoint& at) {
    if (edit_ || import_ || (frame_.world && frame_.world->stepping())) return false;
    edit_ = std::make_unique<TerrainEdit>(tiles_, brush);
    stroke_start_ = at;
    // The step open: no undo and no MCP edit while the button is held.
    if (frame_.world) frame_.world->add_to_step({}, {}, 0);
    edit_->step(at, 0.0);
    take_changes(*edit_);
    return true;
}

void TerrainTools::drag(const RoutePoint& at, const double seconds) {
    if (!edit_) return;
    edit_->step(at, seconds);
    take_changes(*edit_);
}

void TerrainTools::release() {
    end_stroke();
}

void TerrainTools::end_stroke() {
    if (!edit_) return;
    const auto name = std::string(tr(brush_name(edit_->brush().kind)));
    const auto result = finish(std::move(edit_), keep_objects, name);
    stroke_start_.reset();
    last_result_.clear();
    if (result.full_tiles > 0)
        last_result_ = trf("%zu tiles not painted: each has 8 other layers", result.full_tiles);
    else if (result.objects_moved > 0 || result.objects_fixed > 0)
        last_result_ = trf("%zu objects followed the ground, %zu fixed ones (the track's) stayed", result.objects_moved, result.objects_fixed);
}

void TerrainTools::cancel_stroke() {
    if (!edit_) return;
    edit_->cancel();
    take_changes(*edit_);
    edit_.reset();
    stroke_start_.reset();
    if (frame_.world && frame_.world->stepping()) frame_.world->cancel();
}

bool TerrainTools::escape() {
    if (geodata_map_escape()) return true;
    if (marking_) {
        marking_ = false;
        marked_.clear();
        tiles_result_ = tr("No tiles made (Esc).");
        return true;
    }
    if (geo_->marking || geodata_busy()) {
        geodata_cancel();
        return true;
    }
    if (edit_) {
        cancel_stroke();
        return true;
    }
    if (import_) {
        cancel_heightmap();
        return true;
    }
    return false;
}

void TerrainTools::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered) {
    has_mouse_ = false;
    cursor_.reset();
    const bool on = frame_.world && frame_.world->active() && frame_.tab == Tab::edit && frame_.tool == Tool::terrain && frame_.frame
                    && frame_.frame->edit_camera.valid;
    if (!on) {
        if (edit_) end_stroke();
        hovered_tile_.reset();
        fill_shown_.reset();
        return;
    }
    if (const auto shown = std::exchange(fill_shown_, std::nullopt)) outline_tile(*shown, colour_removable, pos, size);
    if (mode_ != TerrainMode::brushes) {
        if (edit_) end_stroke();
        if (mode_ == TerrainMode::geodata) geodata_in_picture(pos, size, hovered);
        else tiles_in_picture(pos, size, hovered);
        return;
    }
    hovered_tile_.reset();
    const auto& io = ImGui::GetIO();
    if ((hovered || edit_) && frame_.bridge && frame_.bridge->ground_under && size.x > 0.0f && size.y > 0.0f) {
        const float x = (io.MousePos.x - pos.x) / size.x, y = (io.MousePos.y - pos.y) / size.y;
        if (x >= 0.0f && y >= 0.0f && x <= 1.0f && y <= 1.0f)
            if (const auto hit = frame_.bridge->ground_under(x, y)) {
                cursor_ = hit->place;
                cursor_height_ = static_cast<float>(hit->place.y);
            }
    }
    if (hovered) shown_at_.reset();
    cursor_shown_ = false;
    if (!cursor_ && shown_at_) {
        cursor_ = shown_at_;
        cursor_height_ = static_cast<float>(shown_at_->y);
        cursor_shown_ = true;
    }
    // A press starts a stroke (Alt turns the view, the right button flies
    // it); Ctrl: the opposite, Shift: smooth.
    if (!edit_ && hovered && cursor_ && !cursor_shown_ && !import_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt) {
        auto brush = brush_;
        brush.invert = io.KeyCtrl;
        if (io.KeyShift) brush.kind = BrushKind::smooth;
        press(brush, point_of(*cursor_));
        return;
    }
    if (!edit_) return;
    has_mouse_ = true;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        release();
        return;
    }
    // The frame's real time (ImGui's): the held dabs by time.
    if (cursor_) drag(point_of(*cursor_), static_cast<double>(io.DeltaTime));
}

void TerrainTools::shortcuts(const bool picture) {
    if (frame_.tool != Tool::terrain || mode_ != TerrainMode::brushes || !picture || ImGui::GetIO().WantTextInput) return;
    if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) brush_.radius = (std::max)(1.0, brush_.radius / 1.25);
    if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) brush_.radius = (std::min)(2000.0, brush_.radius * 1.25);
}

BrushMark TerrainTools::mark() const {
    BrushMark mark;
    if (frame_.tool != Tool::terrain || frame_.tab != Tab::edit || !frame_.world || !frame_.world->active() || !cursor_ || mode_ != TerrainMode::brushes)
        return mark;
    const auto& brush = edit_ ? edit_->brush() : cursor_shown_ ? shown_brush_ : brush_;
    mark.shown = true;
    mark.active = static_cast<bool>(edit_);
    mark.centre = *cursor_;
    mark.radius = static_cast<float>(brush.radius);
    mark.inner = static_cast<float>(brush.radius * std::clamp(brush.hardness, 0.0, 1.0));
    const bool invert = edit_ || cursor_shown_ ? brush.invert : ImGui::GetIO().KeyCtrl;
    mark.colour = brush_colour(ImGui::GetIO().KeyShift && !edit_ && !cursor_shown_ ? BrushKind::smooth : brush.kind, invert);
    if (brush.kind == BrushKind::ramp) {
        mark.ramp = true;
        mark.width = static_cast<float>(brush.ramp_width);
        mark.start = stroke_start_ ? route_position(*stroke_start_, cursor_->y) : *cursor_;
        mark.inner = 0.0f;
    }
    return mark;
}

// A whole stroke (MCP, tests)

StrokeResult TerrainTools::stroke(const BrushSettings& brush, const std::span<const RoutePoint> points, const bool keep, const std::string& name) {
    StrokeResult result;
    if (points.empty()) {
        result.error = "no points";
        return result;
    }
    if (edit_ || import_) {
        result.error = "a stroke or a heightmap's preview is under way in the editor";
        return result;
    }
    auto edit = std::make_unique<TerrainEdit>(tiles_, brush);
    for (const auto& point : points) edit->to(point);
    result = finish(std::move(edit), keep, name);
    // (Over a hole too: the samples' height.)
    const auto height = grid_height([this](const std::int64_t column, const std::int64_t row) { return tiles_.sample(column, row); }, points.back());
    if (height) {
        shown_at_ = route_position(points.back(), *height);
        shown_brush_ = brush;
    }
    return result;
}

// The ground brought to a track

StrokeResult TerrainTools::put_ground(const std::span<const GroundSample> samples, const bool keep,
                                      const std::function<bool(const ObjectKey& key, const RoutePoint& at)>& stays, const std::string& name) {
    StrokeResult result;
    if (edit_ || import_ || (frame_.world && frame_.world->stepping())) {
        result.error = tr("a gesture is under way in the editor: try again");
        return result;
    }
    auto edit = std::make_unique<TerrainEdit>(tiles_, BrushSettings{});
    if (edit->put_samples(samples) == 0) return result;
    result = finish(std::move(edit), keep, name, stays);
    if (result.objects_moved > 0 || result.objects_fixed > 0)
        last_result_ = trf("%zu objects followed the ground, %zu fixed ones (the track's) stayed", result.objects_moved, result.objects_fixed);
    return result;
}

void TerrainTools::drop_ground() {
    if (!tried_) return;
    tried_->cancel();
    take_changes(*tried_);
    tried_.reset();
}

void TerrainTools::try_ground(const std::span<const GroundSample> samples) {
    drop_ground();
    if (edit_ || import_ || samples.empty()) return;
    auto edit = std::make_unique<TerrainEdit>(tiles_, BrushSettings{});
    if (edit->put_samples(samples) == 0) return;
    tried_ = std::move(edit);
    take_changes(*tried_);
}

StrokeResult TerrainTools::keep_ground(const std::function<bool(const ObjectKey& key, const RoutePoint& at)>& stays) {
    if (!tried_) return {};
    return finish(std::move(tried_), keep_objects, {}, stays, false);
}

// Heightmaps

bool TerrainTools::preview_heightmap(const HeightmapSettings& settings, const bool make_tiles, std::string& error) {
    if (edit_) {
        error = "a stroke is under way";
        return false;
    }
    // The import writes no place of its own (relief from geodata does).
    if (settings.geographic && place_open()) {
        error = tr("The project has no place on the globe yet: give it one in \"Real relief: choose on a map\", \"Change...\".");
        return false;
    }
    auto image = read_heightmap(settings, error);
    if (!image) return false;
    mask_.reset();
    if (settings.blend == HeightmapBlend::mask) {
        mask_ = read_mask(settings.mask, error);
        if (!mask_) return false;
    }
    // A file's heightmap over the geodata's relief shown: no longer that.
    geo_->shown.reset();
    auto placed = settings;
    placed.geo = route_geo();
    return preview_image(placed, std::move(*image), make_tiles, error);
}

bool TerrainTools::preview_image(const HeightmapSettings& settings, HeightmapImage image, const bool make_tiles, std::string& error) {
    if (edit_) {
        error = "a stroke is under way";
        return false;
    }
    image_ = std::move(image);
    if (settings.blend != HeightmapBlend::mask) mask_.reset();
    const bool fresh = !import_;
    if (fresh) {
        if (frame_.world && frame_.world->stepping()) {
            error = "a gesture is under way in the editor";
            return false;
        }
        import_ = std::make_unique<TerrainEdit>(tiles_, BrushSettings{});
        // The step open while it is shown: no undo till it is applied or cancelled.
        if (frame_.world) frame_.world->add_to_step({}, {}, 0);
    }
    const auto offset = settings.offset;
    // A tile made here takes the ground "Add ground" would give it with
    // nothing beside it (the project's new ground, else its usual ground).
    const GroundCover cover = make_tiles ? fallback_cover() : GroundCover{};
    const TerrainEdit::MakeTile make = [offset, cover](const std::int32_t x, const std::int32_t z) {
        auto tile = std::make_shared<assets::TerrainTile>(assets::flat_terrain_tile(x, z, offset));
        if (!cover.empty()) cover_tile(*tile, cover);
        return tile;
    };
    if (!import_->heightmap(settings, *image_, mask_ ? &*mask_ : nullptr, make_tiles ? make : TerrainEdit::MakeTile{}, error)) {
        if (fresh) cancel_heightmap();
        return false;
    }
    take_changes(*import_);
    return true;
}

StrokeResult TerrainTools::apply_heightmap(const bool keep) {
    if (!import_) return {};
    auto result = finish(std::move(import_), keep, tr("Import a heightmap"));
    image_.reset();
    mask_.reset();
    return result;
}

void TerrainTools::cancel_heightmap() {
    if (!import_) return;
    import_->cancel();
    take_changes(*import_);
    import_.reset();
    if (frame_.world && frame_.world->stepping()) frame_.world->cancel();
}

// Adding and removing tiles

std::size_t TerrainTools::tile_memory() {
    static const std::size_t bytes = [] {
        auto tile = assets::flat_terrain_tile(0, 0, 0.0);
        if (tile.min_max.levels.empty()) assets::update_terrain_min_max(tile);
        std::size_t total = tile.heights.size() * sizeof(std::uint16_t) + tile.holes.size() + tile.weights[0].size() + tile.weights[1].size();
        for (const auto& level : tile.min_max.levels) total += level.size() * sizeof(level[0]);
        return total;
    }();
    return bytes;
}

namespace {

// A tile's video memory (its heights).
constexpr std::size_t tile_video_memory = static_cast<std::size_t>(assets::terrain_samples) * assets::terrain_samples * sizeof(std::uint16_t);

// A line of text by the cursor in the picture, kept inside it.
void picture_label(ImDrawList* list, const ImVec2 at, const std::string& text, const ImVec2 pos, const ImVec2 size) {
    if (text.empty()) return;
    const float wrap = (std::max)(80.0f, (std::min)(360.0f, size.x - 24.0f));
    const ImVec2 box = ImGui::CalcTextSize(text.c_str(), nullptr, false, wrap);
    ImVec2 a{at.x + 18.0f, at.y + 18.0f};
    a.x = (std::max)(pos.x + 6.0f, (std::min)(a.x, pos.x + size.x - box.x - 6.0f));
    a.y = (std::max)(pos.y + 6.0f, (std::min)(a.y, pos.y + size.y - box.y - 6.0f));
    list->AddRectFilled({a.x - 4.0f, a.y - 2.0f}, {a.x + box.x + 4.0f, a.y + box.y + 2.0f}, IM_COL32(0, 0, 0, 170), 3.0f);
    list->AddText(ImGui::GetFont(), ImGui::GetFontSize(), a, IM_COL32(255, 255, 255, 255), text.c_str(), nullptr, wrap);
}


} // namespace

bool TerrainTools::has_ground(const std::int32_t tile_x, const std::int32_t tile_z) {
    if (tiles_.files_kept(tile_x, tile_z)) return true; // there, not read
    if (const auto held = tiles_.held(tile_x, tile_z)) return *held;
    const TerrainKey key{tile_x, tile_z};
    if (const auto it = files_ground_.find(key); it != files_ground_.end()) return it->second;
    bool ground = false;
    if (frame_.project) {
        std::error_code ec;
        const auto name = std::to_string(tile_x) + "_" + std::to_string(tile_z) + ".terrain.json5";
        ground = fs::exists(frame_.project->terrain() / core::utf8_path(name), ec);
    }
    if (!ground && frame_.bridge && frame_.bridge->vfs && frame_.frame && frame_.frame->route_content) {
        if (!msts_vfs_) msts_vfs_ = frame_.bridge->vfs();
        if (msts_vfs_)
            if (const auto tiles = frame_.frame->route_content->route().resolve(std::string_view("TILES")))
                if (const auto file = tiles->resolve(std::string_view(formats::terrain_tile_name(tile_x, tile_z) + ".t")))
                    ground = msts_vfs_->exists(*file);
    }
    files_ground_[key] = ground;
    return ground;
}

bool TerrainTools::no_ground_near() {
    if (!frame_.world || !frame_.world->active() || !frame_.frame || !frame_.frame->edit_camera.valid) return false;
    const auto& camera = frame_.frame->edit_camera;
    const glm::dvec3 eye = glm::dvec3{camera.origin.tile_x * tile_size + camera.origin.x, 0.0, camera.origin.tile_z * tile_size + camera.origin.z}
                           + glm::dvec3(glm::vec3(glm::inverse(camera.view)[3]));
    const auto [x, z] = tile_of(eye.x, eye.z);
    for (int dx = -1; dx <= 1; ++dx)
        for (int dz = -1; dz <= 1; ++dz)
            if (has_ground(x + dx, z + dz)) return false;
    return true;
}

std::string TerrainTools::tool_line() const {
    if (!frame_.world || !frame_.world->active()) return {};
    if (mode_ == TerrainMode::add_tiles) return tr("A click on an empty square makes ground there, a drag on several");
    if (mode_ == TerrainMode::remove_tiles) return tr("A click removes a tile with nothing on it");
    if (mode_ == TerrainMode::geodata) return tr("A click or a drag marks the tiles the relief is for");
    if (brush_.kind == BrushKind::paint && !brush_.layer.material.empty()) {
        const auto* cover = covers_.find(brush_.layer.material);
        return trf("%s, a repeat every %.4g m; Ctrl rubs it out", (cover ? GroundCovers::shown_name(*cover) : brush_.layer.material).c_str(),
                   static_cast<double>(brush_.layer.tiling));
    }
    return {};
}

void TerrainTools::set_mode(const TerrainMode mode) {
    if (mode == mode_) return;
    if (edit_) end_stroke();
    marking_ = false;
    marked_.clear();
    tiles_result_.clear();
    mode_ = mode;
    // The new tiles' height: the ground's in the view at first.
    if ((mode_ == TerrainMode::add_tiles || mode_ == TerrainMode::geodata) && !height_taken_) (void)take_view_height();
}

bool TerrainTools::take_view_height() {
    if (!frame_.bridge || !frame_.bridge->ground_under) return false;
    const auto hit = frame_.bridge->ground_under(0.5f, 0.5f);
    if (!hit) return false;
    new_tile_height = std::round(hit->place.y * 100.0) / 100.0;
    height_taken_ = true;
    return true;
}

const std::set<TerrainKey>& TerrainTools::track_tiles() {
    auto* world = frame_.world;
    if (!world || !world->active()) {
        track_tiles_.clear();
        return track_tiles_;
    }
    // A piece of the track: the tiles it crosses.
    const auto add_segment = [this](const glm::dvec3& a, const glm::dvec3& b) {
        const auto ta = tile_of(a.x, a.z), tb = tile_of(b.x, b.z);
        track_tiles_.insert(ta);
        if (tb == ta) return;
        track_tiles_.insert(tb);
        for (const TerrainKey other : {TerrainKey{ta.first, tb.second}, TerrainKey{tb.first, ta.second}})
            if (other != ta && other != tb && segment_meets(a.x, a.z, b.x, b.z, tile_area(other.first, other.second))) track_tiles_.insert(other);
    };
    const auto add_line = [&](const glm::dvec3& a, const glm::dvec3& b) {
        const int steps = (std::max)(1, static_cast<int>(std::ceil(glm::length(b - a) / 10.0)));
        for (int i = 0; i < steps; ++i) add_segment(a + (b - a) * (static_cast<double>(i) / steps), a + (b - a) * (static_cast<double>(i + 1) / steps));
    };
    // The track scene when it has track (an empty one is made when a tool
    // asks for it: a project converted before it came has its track in the
    // route's database only).
    const auto scenes = world->scenes();
    auto* scene = std::find(scenes.begin(), scenes.end(), SceneKey::track_scene()) != scenes.end() ? world->scene(SceneKey::track_scene()) : nullptr;
    if (scene && std::none_of(scene->roots().begin(), scene->roots().end(), [](const scene::Object* root) { return track::is_track_object(*root); }))
        scene = nullptr;
    if (scene) {
        if (!track_tiles_of_route_ && track_tiles_revision_ == world->track_revision()) return track_tiles_;
        track_tiles_.clear();
        track_tiles_of_route_ = false;
        track_tiles_revision_ = world->track_revision();
        // Every path along, 10 m at a time.
        std::set<scene::ObjectId> known;
        const auto index = track::index_track_paths(*scene, world->track_pieces());
        for (const auto& entry : index.entries) {
            known.insert(entry.track);
            const auto& line = entry.line;
            if (!line.pose || line.length <= 0.0) {
                add_segment(entry.start, entry.start);
                continue;
            }
            const int steps = (std::max)(1, static_cast<int>(std::ceil(line.length / 10.0)));
            auto last = line.pose(0.0).position;
            for (int i = 1; i <= steps; ++i) {
                const auto next = line.pose(line.length * static_cast<double>(i) / steps).position;
                add_segment(last, next);
                last = next;
            }
        }
        // A track object whose paths are not known (its pieces not read): where it stands.
        for (auto* root : scene->roots())
            if (track::is_track_object(*root) && !known.contains(root->id()))
                if (const auto pose = world->route_pose(World::key_of(SceneKey::track_scene(), *root))) track_tiles_.insert({pose->tile_x, pose->tile_z});
        return track_tiles_;
    }
    // No track scene: the built route's database (its sections' chords).
    if (track_tiles_of_route_) return track_tiles_;
    track_tiles_.clear();
    track_tiles_of_route_ = true;
    if (!frame_.frame || !frame_.frame->route_content) return track_tiles_;
    const auto database = frame_.frame->route_content->track_database();
    for (const auto& node : database.nodes) {
        if (node.kind != formats::TrackNodeKind::vector) continue;
        std::optional<glm::dvec3> last;
        for (const auto& section : node.sections) {
            const glm::dvec3 at{section.tile_x * tile_size + section.x, section.y, section.tile_z * tile_size + section.z};
            if (last) add_line(*last, at);
            else add_segment(at, at);
            last = at;
        }
    }
    return track_tiles_;
}

TileContents TerrainTools::tile_contents(const std::int32_t tile_x, const std::int32_t tile_z) {
    TileContents out;
    out.ground = has_ground(tile_x, tile_z);
    auto* world = frame_.world;
    if (!world || !world->active()) return out;
    if (frame_.planted) out.planted = frame_.planted(tile_x, tile_z);
    const auto scenes = world->scenes();
    const auto listed = [&](const SceneKey& key) { return std::find(scenes.begin(), scenes.end(), key) != scenes.end(); };
    // Its scene's objects (track among them: track).
    const auto tile = SceneKey::tile(tile_x, tile_z);
    if (listed(tile))
        if (auto* scene = world->scene(tile))
            for (auto* root : scene->roots()) {
                if (track::is_track_object(*root)) out.track = true;
                else ++out.objects;
            }
    // The track scene's objects standing on it (signals, posts).
    if (listed(SceneKey::track_scene()))
        if (auto* scene = world->scene(SceneKey::track_scene()))
            for (auto* root : scene->roots()) {
                if (track::is_track_object(*root)) continue;
                const auto pose = world->route_pose(World::key_of(SceneKey::track_scene(), *root));
                if (pose && pose->tile_x == tile_x && pose->tile_z == tile_z) ++out.objects;
            }
    if (track_tiles().contains({tile_x, tile_z})) out.track = true;
    return out;
}

const TileContents& TerrainTools::hovered_contents(const TerrainKey& key) {
    const auto revision = frame_.world ? frame_.world->revision() : 0;
    if (!contents_seen_ || contents_seen_->key != key || contents_seen_->revision != revision
        || (frame_.planted && contents_seen_->contents.planted != frame_.planted(key.first, key.second)))
        contents_seen_ = ContentsSeen{key, revision, tile_contents(key.first, key.second)};
    return contents_seen_->contents;
}

std::string TerrainTools::why_kept(const std::int32_t tile_x, const std::int32_t tile_z, const TileContents& contents) {
    if (!contents.ground) return trf("Tile %d, %d has no ground to remove.", tile_x, tile_z);
    if (contents.objects > 0 && contents.track)
        return trf("Tile %d, %d stays: %zu objects and track are on it. Take them away first.", tile_x, tile_z, contents.objects);
    if (contents.objects > 0) return trf("Tile %d, %d stays: %zu objects are on it. Take them away first.", tile_x, tile_z, contents.objects);
    if (contents.track) return trf("Tile %d, %d stays: track runs over it. Take the track away first.", tile_x, tile_z);
    if (contents.planted > 0) return trf("Tile %d, %d stays: the Fill tool's trees are on it (%zu). Erase them first.", tile_x, tile_z, contents.planted);
    return {};
}

StrokeResult TerrainTools::add_tiles(const std::span<const TerrainKey> keys, const double height) {
    StrokeResult result;
    if (edit_ || import_ || (frame_.world && frame_.world->stepping())) {
        result.error = tr("Something else is being changed (a stroke, a heightmap shown): finish it first.");
        return result;
    }
    std::vector<TerrainKey> make;
    for (const auto& key : keys)
        if (std::find(make.begin(), make.end(), key) == make.end() && !has_ground(key.first, key.second)) make.push_back(key);
    if (make.empty()) {
        for (const auto& [x, z] : keys)
            if (tiles_.files_kept(x, z)) {
                result.error = trf("Tile %d, %d is left alone: its file is there and was not read.", x, z);
                return result;
            }
        result.error = tr("There is ground on every square chosen already.");
        return result;
    }
    if (make.size() > TerrainEdit::most_added_tiles) {
        result.error = trf("%zu tiles at once is too many: at most %zu.", make.size(), TerrainEdit::most_added_tiles);
        return result;
    }
    const auto [west, east] = std::minmax_element(make.begin(), make.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const auto [south, north] = std::minmax_element(make.begin(), make.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    if (east->first - west->first >= TerrainEdit::widest_added || north->second - south->second >= TerrainEdit::widest_added) {
        result.error = trf("The squares chosen spread too wide: at most %d tiles a side.", TerrainEdit::widest_added);
        return result;
    }
    auto edit = std::make_unique<TerrainEdit>(tiles_, BrushSettings{});
    std::string error;
    if (!edit->add_tiles(make, height, error, fallback_cover())) {
        edit->cancel();
        take_changes(*edit);
        result.error = trf("No tiles made: %s", error.c_str());
        return result;
    }
    last_covers_ = edit->made_covers();
    result = finish(std::move(edit), false, tr("Add ground"));
    contents_seen_.reset();
    return result;
}

StrokeResult TerrainTools::remove_tile(const std::int32_t tile_x, const std::int32_t tile_z) {
    StrokeResult result;
    if (edit_ || import_ || (frame_.world && frame_.world->stepping())) {
        result.error = tr("Something else is being changed (a stroke, a heightmap shown): finish it first.");
        return result;
    }
    if (tiles_.shared(tile_x, tile_z) == nullptr && tiles_.files_kept(tile_x, tile_z)) {
        result.error = trf("Tile %d, %d is left alone: its file is there and was not read.", tile_x, tile_z);
        return result;
    }
    if (const auto why = why_kept(tile_x, tile_z, tile_contents(tile_x, tile_z)); !why.empty()) {
        result.error = why;
        return result;
    }
    auto edit = std::make_unique<TerrainEdit>(tiles_, BrushSettings{});
    std::string error;
    if (!edit->remove_tile(tile_x, tile_z, error)) {
        result.error = trf("Tile %d, %d not removed: %s", tile_x, tile_z, error.c_str());
        return result;
    }
    result = finish(std::move(edit), false, tr("Remove a tile"));
    contents_seen_.reset();
    return result;
}

bool TerrainTools::project_has_ground(const std::int32_t tile_x, const std::int32_t tile_z) const {
    if (!frame_.project) return false;
    std::error_code ec;
    const auto name = std::to_string(tile_x) + "_" + std::to_string(tile_z) + ".terrain.json5";
    if (fs::exists(frame_.project->terrain() / core::utf8_path(name), ec)) return true;
    const auto folder = msts_tiles_folder();
    if (folder.empty()) return false;
    const auto stem = formats::terrain_tile_name(tile_x, tile_z) + ".t";
    if (fs::exists(folder / core::utf8_path(stem), ec)) return true;
    const auto lower = core::fold_case(stem);
    for (const auto& entry : fs::directory_iterator(folder, ec))
        if (core::fold_case(core::path_text(entry.path().filename())) == lower) return true;
    return false;
}

GroundCover TerrainTools::fallback_cover() {
    if (frame_.project) {
        const auto& ground = frame_.project->new_ground;
        if (!ground.material.empty())
            return GroundCover{.layer = assets::TerrainLayer{.material = ground.material, .tiling = static_cast<float>(ground.tiling)}};
        if (!ground.texture.empty()) return texture_cover(ground.texture, ground.microtexture);
    }
    return usual_ground();
}

void TerrainTools::rename_files(
    const std::function<std::vector<std::optional<std::string>>(const TerrainKey*, const std::vector<project::Reference>&)>& names) {
    for (const auto& key : tiles_.keys()) {
        auto* tile = tiles_.loaded(key.first, key.second);
        if (!tile) continue;
        const auto references = project::ground_references({}, *tile).references;
        project::rename_in_ground(*tile, project::names_by_place(references, names(&key, references)));
        tiles_.renamed(key);
    }
    if (auto& material = brush_.layer.material; !material.empty()) {
        const auto now = names(nullptr, {{.text = material, .look = project::LookIn::content, .what = "new_ground.material"}});
        if (now.size() == 1 && now.front()) material = *now.front();
    }
    usual_ground_.reset();
}

const GroundCover& TerrainTools::usual_ground() {
    if (usual_ground_) return *usual_ground_;
    usual_ground_.emplace();
    if (!frame_.project) return *usual_ground_;
    // Each tile's ground by its description: MSTS's patches each by its
    // texture, else its first layer as a tile's patches (256).
    std::map<std::string, std::pair<double, GroundCover>> found;
    const auto add = [&](GroundCover cover, const double count) {
        auto key = cover.key();
        auto [it, fresh] = found.try_emplace(std::move(key), 0.0, std::move(cover));
        it->second.first += count;
    };
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(frame_.project->terrain(), ec)) {
        const auto name = core::fold_case(core::path_text(entry.path().filename()));
        if (!name.ends_with(".terrain.json5") || !entry.is_regular_file(ec)) continue;
        std::ifstream in(entry.path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const auto parsed = json5::parse(text);
        if (!parsed.ok() || !parsed.value->is_object()) continue;
        const auto& v = *parsed.value;
        const auto* patches = v.find("patches");
        const auto* shaders = patches && patches->is_object() ? patches->find("shaders") : nullptr;
        const auto* list = patches && patches->is_object() ? patches->find("list") : nullptr;
        if (shaders && shaders->is_array() && list && list->is_array() && !list->items.empty()) {
            std::map<std::size_t, std::pair<double, formats::TerrainPatch>> counts;
            for (const auto& p : list->items) {
                if (!p.is_array() || p.items.size() != 14 || !std::all_of(p.items.begin(), p.items.end(), [](const json5::Value& n) { return n.is_number(); }))
                    continue;
                const auto at = [&](const std::size_t i) { return static_cast<float>(p.items[i].number); };
                const auto shader = static_cast<std::size_t>(p.items[6].number);
                auto [it, fresh] = counts.try_emplace(shader);
                it->second.first += 1.0;
                if (fresh) {
                    auto& patch = it->second.second;
                    patch.factor_y = at(4);
                    patch.u0 = at(7), patch.v0 = at(8), patch.du_dx = at(9), patch.du_dz = at(10), patch.dv_dx = at(11), patch.dv_dz = at(12);
                    patch.error_bias = at(13);
                }
            }
            for (const auto& [index, count] : counts) {
                if (index >= shaders->items.size() || !shaders->items[index].is_object()) continue;
                const auto& s = shaders->items[index];
                formats::TerrainShader shader;
                if (const auto* n = s.find("name"); n && n->is_string()) shader.name = n->string;
                if (const auto* t = s.find("textures"); t && t->is_array())
                    for (const auto& file : t->items)
                        if (file.is_string()) shader.textures.push_back(file.string);
                if (shader.textures.empty()) continue;
                add(GroundCover{.shader = std::move(shader), .patch = count.second}, count.first);
            }
            continue;
        }
        if (const auto* layers = v.find("layers"); layers && layers->is_array() && !layers->items.empty() && layers->items[0].is_object()) {
            const auto& first = layers->items[0];
            const auto* material = first.find("material");
            if (!material || !material->is_string() || material->string.empty()) continue;
            assets::TerrainLayer layer{.material = material->string};
            if (const auto* tiling = first.find("tiling"); tiling && tiling->is_number() && tiling->number > 0.0)
                layer.tiling = static_cast<float>(tiling->number);
            add(GroundCover{.layer = layer}, 256.0);
        }
    }
    const std::pair<double, GroundCover>* best = nullptr;
    for (const auto& [key, ground] : found)
        if (!best || ground.first > best->first) best = &ground;
    if (best) usual_ground_ = best->second;
    return *usual_ground_;
}

bool TerrainTools::set_new_ground(const project::NewGround& ground, std::string& message) {
    if (!frame_.set_new_ground) {
        message = tr("No project is open.");
        return false;
    }
    std::string error;
    if (!frame_.set_new_ground(ground, error)) {
        message = trf("project.json5 is not written: %s", error.c_str());
        return false;
    }
    return true;
}

const std::vector<TrashedTile>& TerrainTools::trash() {
    if (!trash_) trash_ = frame_.project ? trashed_tiles(frame_.project->root) : std::vector<TrashedTile>{};
    return *trash_;
}

namespace {

[[nodiscard]] std::optional<TrashedTile> trash_item_named(const std::vector<TrashedTile>& items, const std::string& name) {
    for (const auto& item : items)
        if (core::path_text(item.folder.filename()) == name) return item;
    return std::nullopt;
}

} // namespace

bool TerrainTools::restore_trashed(const std::string& name, std::string& message) {
    if (!frame_.project) {
        message = tr("No project is open.");
        return false;
    }
    const auto item = trash_item_named(trash(), name);
    if (!item) {
        message = trf("The trash has no \"%s\".", name.c_str());
        return false;
    }
    const auto [x, z] = item->tile;
    if (edit_ || import_ || (frame_.world && frame_.world->stepping())) {
        message = tr("Something else is being changed (a stroke, a heightmap shown): finish it first.");
        return false;
    }
    if (tiles_.held(x, z).value_or(false) || project_has_ground(x, z)) {
        message = trf("Tile %d, %d is not put back: there is ground in its place again. Remove that tile first, then put this one back.", x, z);
        return false;
    }
    if (tiles_.is_changed(x, z)) {
        message = trf("Tile %d, %d is not put back: its place has changes not saved. Save the project (Ctrl+S) first.", x, z);
        return false;
    }
    std::string error;
    const bool ok = restore_from_trash(frame_.project->root, *item, error);
    trash_.reset();
    if (!ok) {
        message = trf("Tile %d, %d is not put back: %s", x, z, error.c_str());
        return false;
    }
    // The tile read again from its files and shown (an MSTS tile alone:
    // once the route is built again).
    tiles_.forget_trashed(item->tile);
    tiles_.forget(x, z);
    files_ground_.erase(item->tile);
    contents_seen_.reset();
    usual_ground_.reset();
    if (tiles_.shared(x, z)) push_change({.tile = item->tile, .whole = true});
    else restored_pending_.insert(item->tile);
    message = trf("Tile %d, %d is back in the project.", x, z);
    return true;
}

bool TerrainTools::delete_trashed(const std::string& name, std::string& message) {
    if (!frame_.project) {
        message = tr("No project is open.");
        return false;
    }
    const auto item = trash_item_named(trash(), name);
    if (!item) {
        message = trf("The trash has no \"%s\".", name.c_str());
        return false;
    }
    const auto [x, z] = item->tile;
    std::string error;
    const bool ok = delete_from_trash(frame_.project->root, *item, error);
    trash_.reset();
    if (!ok) {
        message = trf("Tile %d, %d is not deleted from the trash: %s", x, z, error.c_str());
        return false;
    }
    tiles_.forget_trashed(item->tile);
    message = trf("Tile %d, %d is deleted for good.", x, z);
    return true;
}

std::optional<ImVec2> TerrainTools::on_screen(const double x, const double y, const double z, const ImVec2 pos, const ImVec2 size) const {
    const auto& camera = frame_.frame->edit_camera;
    const glm::dvec3 origin{camera.origin.tile_x * tile_size + camera.origin.x, camera.origin.y, camera.origin.tile_z * tile_size + camera.origin.z};
    const glm::vec3 p(glm::dvec3(x, y, z) - origin);
    const glm::mat4 projection = glm::perspective(camera.fov, camera.aspect, 0.05f, 10000.0f);
    const glm::vec4 clip = projection * camera.view * glm::vec4(p, 1.0f);
    if (clip.w <= 0.05f) return std::nullopt;
    const float sx = clip.x / clip.w, sy = clip.y / clip.w;
    if (std::abs(sx) > 4.0f || std::abs(sy) > 4.0f) return std::nullopt;
    return ImVec2{pos.x + (sx + 1.0f) * 0.5f * size.x, pos.y + (1.0f - sy) * 0.5f * size.y};
}

// A tile's edges on its ground, just inside it (they are the neighbours' too).
void TerrainTools::outline_tile(const TerrainKey& key, const ImU32 colour, const ImVec2 pos, const ImVec2 size) const {
    auto* list = ImGui::GetWindowDrawList();
    const auto area = tile_area(key.first, key.second);
    const auto edge = [&](const double x0, const double z0, const double x1, const double z1) {
        constexpr int parts = 48;
        std::optional<ImVec2> last;
        for (int i = 0; i <= parts; ++i) {
            const double f = static_cast<double>(i) / parts;
            const RoutePoint at{x0 + (x1 - x0) * f, z0 + (z1 - z0) * f};
            std::optional<ImVec2> p;
            if (frame_.bridge && frame_.bridge->ground_at)
                if (const auto hit = frame_.bridge->ground_at(route_position(at))) p = on_screen(at.x, hit->place.y + 0.5, at.z, pos, size);
            if (p && last) list->AddLine(*last, *p, colour, 3.0f);
            last = p;
        }
    };
    const double in = 1.0;
    edge(area.west + in, area.south + in, area.east - in, area.south + in);
    edge(area.east - in, area.south + in, area.east - in, area.north - in);
    edge(area.east - in, area.north - in, area.west + in, area.north - in);
    edge(area.west + in, area.north - in, area.west + in, area.south + in);
}

void TerrainTools::tiles_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered) {
    hovered_tile_.reset();
    if (size.x <= 0.0f || size.y <= 0.0f) return;
    const auto& io = ImGui::GetIO();
    const auto& camera = frame_.frame->edit_camera;
    auto* list = ImGui::GetWindowDrawList();
    const glm::dvec3 origin{camera.origin.tile_x * tile_size + camera.origin.x, camera.origin.y, camera.origin.tile_z * tile_size + camera.origin.z};
    const glm::mat4 to_scene = glm::inverse(camera.view);
    const glm::dvec3 eye = origin + glm::dvec3(glm::vec3(to_scene[3]));
    const auto eye_tile = tile_of(eye.x, eye.z);
    const float mx = (io.MousePos.x - pos.x) / size.x, my = (io.MousePos.y - pos.y) / size.y;
    const bool inside = mx >= 0.0f && my >= 0.0f && mx <= 1.0f && my <= 1.0f;
    const bool pointing = (hovered || marking_) && inside && !io.KeyAlt;
    std::optional<SurfaceHit> ground;
    if (pointing && frame_.bridge && frame_.bridge->ground_under) ground = frame_.bridge->ground_under(mx, my);
    constexpr int reach = 4; // tiles round the view's
    std::string label;

    if (mode_ == TerrainMode::add_tiles) {
        const double h = new_tile_height;
        // The square under the cursor: where its ray meets the grid's plane,
        // no ground nearer.
        if (pointing) {
            const float t = std::tan(camera.fov * 0.5f);
            const glm::vec3 seen{(mx * 2.0f - 1.0f) * t * camera.aspect, (1.0f - my * 2.0f) * t, -1.0f};
            const glm::dvec3 direction = glm::normalize(glm::dvec3(glm::vec3(to_scene * glm::vec4(seen, 0.0f))));
            if (std::abs(direction.y) > 1e-6) {
                const double s = (h - eye.y) / direction.y;
                if (s > 0.0) {
                    const auto at = eye + direction * s;
                    const auto key = tile_of(at.x, at.z);
                    bool hidden = false;
                    if (ground) {
                        const glm::dvec3 g{ground->place.tile_x * tile_size + ground->place.x, ground->place.y,
                                           ground->place.tile_z * tile_size + ground->place.z};
                        hidden = glm::length(g - eye) < s;
                    }
                    if (!hidden && std::abs(key.first - eye_tile.first) <= reach && std::abs(key.second - eye_tile.second) <= reach
                        && !has_ground(key.first, key.second))
                        hovered_tile_ = key;
                }
            }
        }
        // A press starts the marking, a drag adds squares, the release makes
        // their tiles (one step of the undo).
        if (!marking_) {
            if (hovered && hovered_tile_ && !io.KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                marking_ = true;
                marked_ = {*hovered_tile_};
            }
        } else {
            has_mouse_ = true;
            if (hovered_tile_ && std::find(marked_.begin(), marked_.end(), *hovered_tile_) == marked_.end()
                && marked_.size() < TerrainEdit::most_added_tiles)
                marked_.push_back(*hovered_tile_);
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                const auto keys = std::exchange(marked_, {});
                marking_ = false;
                const auto result = add_tiles(keys, new_tile_height);
                tiles_result_ = result.error.empty() ? trf("Made %zu tiles of ground (one step of the undo).", result.tiles) : result.error;
            }
        }
        // The grid: the squares with no ground round the view.
        const auto point = [&](const double x, const double z) { return on_screen(x, h, z, pos, size); };
        for (int dz = -reach; dz <= reach; ++dz)
            for (int dx = -reach; dx <= reach; ++dx) {
                const TerrainKey key{eye_tile.first + dx, eye_tile.second + dz};
                if (has_ground(key.first, key.second)) continue;
                const auto area = tile_area(key.first, key.second);
                const bool marked = std::find(marked_.begin(), marked_.end(), key) != marked_.end();
                if (marked || hovered_tile_ == key) {
                    constexpr int parts = 8;
                    const double step = tile_size / parts;
                    for (int j = 0; j < parts; ++j)
                        for (int i = 0; i < parts; ++i) {
                            const double x0 = area.west + i * step, z0 = area.south + j * step;
                            const auto a = point(x0, z0), b = point(x0 + step, z0), c = point(x0 + step, z0 + step), d = point(x0, z0 + step);
                            if (a && b && c && d) list->AddQuadFilled(*a, *b, *c, *d, marked ? colour_marked : colour_square);
                        }
                }
                const auto edge = [&](const double x0, const double z0, const double x1, const double z1) {
                    constexpr int parts = 32;
                    std::optional<ImVec2> last;
                    for (int i = 0; i <= parts; ++i) {
                        const double f = static_cast<double>(i) / parts;
                        const auto p = point(x0 + (x1 - x0) * f, z0 + (z1 - z0) * f);
                        if (p && last) list->AddLine(*last, *p, colour_grid, 1.5f);
                        last = p;
                    }
                };
                edge(area.west, area.south, area.east, area.south);
                edge(area.east, area.south, area.east, area.north);
                edge(area.east, area.north, area.west, area.north);
                edge(area.west, area.north, area.west, area.south);
            }
        if (marking_) label = trf("Marked: %zu squares. Let go of the button to make them (Esc: none).", marked_.size());
        else if (hovered_tile_) label = trf("Square %d, %d: a click makes ground here.", hovered_tile_->first, hovered_tile_->second);
    } else {
        // The tile of ground under the cursor, outlined on it: green when it
        // may be removed, red when it stays.
        if (ground)
            hovered_tile_ = tile_of(ground->place.tile_x * tile_size + ground->place.x, ground->place.tile_z * tile_size + ground->place.z);
        if (hovered_tile_ && has_ground(hovered_tile_->first, hovered_tile_->second)) {
            const auto key = *hovered_tile_;
            const auto why = why_kept(key.first, key.second, hovered_contents(key));
            outline_tile(key, why.empty() ? colour_removable : colour_kept, pos, size);
            label = why.empty() ? trf("Tile %d, %d: nothing stands on it, a click removes it.", key.first, key.second) : why;
            if (hovered && why.empty() && !io.KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                const auto result = remove_tile(key.first, key.second);
                tiles_result_ = result.error.empty() ? trf("Tile %d, %d removed (one step of the undo).", key.first, key.second) : result.error;
            }
        } else {
            hovered_tile_.reset();
        }
    }
    if (hovered && inside) picture_label(list, io.MousePos, label, pos, size);
}

void TerrainTools::add_ui() {
    if (double_row(tr("New tile's height, m"), "##terrain_new_height", new_tile_height, 1.0, "%.2f")) height_typed_ = true;
    if (ui::wrapped_button(tr("Take the ground's height in the middle of the view"))) {
        if (take_view_height()) height_typed_ = true;
        else tiles_result_ = tr("No ground in the middle of the view.");
    }
    ui::wrapped_hint(tr("Beside other ground a new tile carries on from its edge."));
    // Typed in (or taken): kept in the project once no field is being typed in.
    if (height_typed_ && !ImGui::IsAnyItemActive() && frame_.project) {
        height_typed_ = false;
        auto ground = frame_.project->new_ground;
        ground.height = new_tile_height;
        std::string message;
        if (!set_new_ground(ground, message)) tiles_result_ = message;
    }
    new_ground_ui();
    std::size_t count = 0;
    if (marking_) {
        count = marked_.size();
        ui::wrapped_text(trf("Marked: %zu squares. Let go of the button to make them (Esc: none).", count).c_str());
    } else if (hovered_tile_) {
        count = 1;
        const auto [x, z] = *hovered_tile_;
        int sides = 0;
        for (const auto& [dx, dz] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}})
            if (has_ground(x + dx, z + dz)) ++sides;
        ui::wrapped_text(trf("Square %d, %d: a click makes one tile here; %d of its 4 sides join ground.", x, z, sides).c_str());
    } else {
        ui::wrapped_text(tr("Point at an empty square of the grid in the picture."));
    }
    constexpr double mb = 1024.0 * 1024.0;
    const double memory = static_cast<double>(tile_memory()) / mb, video = static_cast<double>(tile_video_memory) / mb;
    if (count > 0)
        ui::wrapped_text(trf("New tiles: %zu. They take about %.1f MB of memory and %.1f MB of video memory.", count, memory * static_cast<double>(count),
                             video * static_cast<double>(count))
                             .c_str());
    else
        ui::wrapped_hint(trf("A tile takes about %.1f MB of memory and %.1f MB of video memory; %zu tiles at most at once.", memory, video,
                             TerrainEdit::most_added_tiles)
                             .c_str());
}

void TerrainTools::new_ground_ui() {
    if (!frame_.project) return;
    const auto& ground = frame_.project->new_ground;
    const auto& set = ground.material.empty() ? ground.texture : ground.material;
    // The fields follow the project's value, unless being typed in.
    if (!ImGui::IsAnyItemActive() && (ground_field_of_ != set || micro_field_ != ground.microtexture || tiling_field_ != static_cast<float>(ground.tiling))) {
        ground_field_ = set;
        ground_field_of_ = set;
        micro_field_ = ground.microtexture;
        tiling_field_ = static_cast<float>(ground.tiling);
    }
    ImGui::Spacing();
    ui::wrapped_text(tr("The cover of a tile with no ground beside it"));
    if (auto chosen = ground.material; covers_.draw_tiles("##terrain_new_covers", chosen, 2.0f)) {
        auto next = ground;
        next.material = chosen;
        next.tiling = static_cast<double>(tiling_of(chosen));
        next.texture.clear();
        next.microtexture.clear();
        std::string message;
        if (!set_new_ground(next, message)) tiles_result_ = message;
        return;
    }
    row_label(tr("A material (.material.json5) or a TERRTEX texture (.ace)"));
    char text[512]{};
    std::snprintf(text, sizeof text, "%s", ground_field_.c_str());
    if (ImGui::InputText("##terrain_new_ground", text, sizeof text)) ground_field_ = text;
    bool changed = ImGui::IsItemDeactivatedAfterEdit();
    const bool material = core::fold_case(ground_field_).ends_with(".json5");
    if (material) {
        (void)float_row(tr("Its textures repeat every"), "##terrain_new_tiling", tiling_field_, 0.25f, 100.0f, tr("%.1f m"), true);
        changed = changed || ImGui::IsItemDeactivatedAfterEdit();
    } else if (!ground_field_.empty()) {
        row_label(tr("Its microtexture (.ace of TERRTEX; empty: microtex.ace)"));
        char micro[512]{};
        std::snprintf(micro, sizeof micro, "%s", micro_field_.c_str());
        if (ImGui::InputText("##terrain_new_micro", micro, sizeof micro)) micro_field_ = micro;
        changed = changed || ImGui::IsItemDeactivatedAfterEdit();
    }
    if (changed) {
        auto next = ground;
        next.material = material ? ground_field_ : std::string();
        next.tiling = material ? static_cast<double>(tiling_field_) : 4.0;
        next.texture = material ? std::string() : ground_field_;
        next.microtexture = material || ground_field_.empty() ? std::string() : micro_field_;
        std::string message;
        if (set_new_ground(next, message)) ground_field_of_ = ground_field_;
        else tiles_result_ = message;
    }
    if (ground_field_.empty()) {
        const auto& usual = usual_ground();
        if (usual.empty()) ui::wrapped_hint(tr("Not set, and the project's tiles have no ground to take: such a tile stays grey."));
        else ui::wrapped_hint(trf("Not set: the ground most of the project's tiles have is taken, %s.", usual.name().c_str()).c_str());
    }
}

void TerrainTools::trash_ui() {
    if (!frame_.project) return;
    ImGui::Separator();
    ui::wrapped_text(tr("Trash: removed tiles"));
    const auto& items = trash();
    if (items.empty()) {
        ui::wrapped_hint(tr("Empty. A removed tile comes here when the project is saved, and can be put back from here."));
        return;
    }
    ui::wrapped_hint(tr("They lie in the project's Trash folder till deleted for good."));
    std::optional<std::string> put_back, ask;
    const float row = ImGui::GetTextLineHeightWithSpacing() * 2.0f + ImGui::GetFrameHeightWithSpacing();
    const float height = (std::min)(static_cast<float>(items.size()), 5.0f) * row + ImGui::GetStyle().WindowPadding.y * 2.0f;
    if (ImGui::BeginChild("##terrain_trash", {0.0f, height}, ImGuiChildFlags_Borders)) {
        for (std::size_t i = 0; i < items.size(); ++i) {
            const auto& item = items[i];
            const auto name = core::path_text(item.folder.filename());
            ImGui::PushID(static_cast<int>(i));
            ui::wrapped_text(
                trf("Tile %d, %d: removed %s, %zu files.", item.tile.first, item.tile.second, item.removed.c_str(), item.files.size()).c_str());
            if (ImGui::Button(tr("Put back"))) put_back = name;
            ui::same_line_for(tr("Delete for good"));
            if (ImGui::Button(tr("Delete for good"))) ask = name;
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    if (put_back) (void)restore_trashed(*put_back, tiles_result_);
    if (ask) {
        trash_confirm_ = *ask;
        ImGui::OpenPopup("###terrain_trash_delete");
    }
    const std::string title = std::string(tr("Delete for good")) + "###terrain_trash_delete";
    if (ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const auto item = trash_item_named(trash(), trash_confirm_);
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        if (item)
            ImGui::TextUnformatted(trf("Delete tile %d, %d for good? Its files are erased from the project's Trash folder, and it can no longer be "
                                       "put back.",
                                       item->tile.first, item->tile.second)
                                       .c_str());
        ImGui::PopTextWrapPos();
        if (ImGui::Button(tr("Delete for good"))) {
            (void)delete_trashed(trash_confirm_, tiles_result_);
            ImGui::CloseCurrentPopup();
        }
        ui::same_line_for(tr("Cancel"));
        if (ImGui::Button(tr("Cancel"))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void TerrainTools::remove_ui() {
    ui::wrapped_text(tr("Click a tile with no objects and no track on it to remove it."));
    if (hovered_tile_) {
        const auto [x, z] = *hovered_tile_;
        const auto why = why_kept(x, z, hovered_contents(*hovered_tile_));
        if (why.empty()) ui::wrapped_text(trf("Tile %d, %d: nothing stands on it, a click removes it.", x, z).c_str());
        else ui::wrapped_text(why.c_str());
    } else {
        ui::wrapped_text(tr("Point at a tile of ground in the picture."));
    }
    ui::wrapped_hint(tr("Ctrl+Z brings it back; after saving, the trash below."));
}

// Settings

json5::Value TerrainTools::settings_json() const {
    auto value = mcp::object_value({
        {"brush", mcp::string_value(brush_key(brush_.kind))},
        {"radius", mcp::number_value(brush_.radius)},
        {"strength", mcp::number_value(brush_.strength)},
        {"falloff", mcp::string_value(falloff_key(brush_.falloff))},
        {"hardness", mcp::number_value(brush_.hardness)},
        {"spacing", mcp::number_value(brush_.spacing)},
        {"height", mcp::number_value(brush_.height)},
        {"seed", mcp::number_value(brush_.seed)},
        {"noise_size", mcp::number_value(brush_.noise_size)},
        {"octaves", mcp::number_value(brush_.octaves)},
        {"noise_height", mcp::number_value(brush_.noise_height)},
        {"ramp_width", mcp::number_value(brush_.ramp_width)},
        {"material", mcp::string_value(brush_.layer.material)},
        {"tiling", mcp::number_value(brush_.layer.tiling)},
        {"keep_objects", mcp::boolean_value(keep_objects)},
    });
    mcp::set_member(value, "geodata", geodata_settings());
    return value;
}

namespace {

// A brush's settings from JSON (the settings file, an MCP call): those
// given, the rest as `base` has them.
BrushSettings brush_from(const json5::Value& v, BrushSettings base) {
    if (const auto kind = brush_of(string_of(v.find("brush")))) base.kind = *kind;
    base.radius = std::clamp(number_of(v.find("radius"), base.radius), 0.5, 5000.0);
    base.strength = std::clamp(number_of(v.find("strength"), base.strength), 0.0, 1.0);
    if (const auto falloff = falloff_of(string_of(v.find("falloff")))) base.falloff = *falloff;
    base.hardness = std::clamp(number_of(v.find("hardness"), base.hardness), 0.0, 1.0);
    base.spacing = std::clamp(number_of(v.find("spacing"), base.spacing), 0.02, 4.0);
    base.height = number_of(v.find("height"), base.height);
    base.seed = static_cast<std::uint32_t>(std::clamp(number_of(v.find("seed"), base.seed), 0.0, 4294967295.0));
    base.noise_size = std::clamp(number_of(v.find("noise_size"), base.noise_size), 1.0, 10000.0);
    base.octaves = static_cast<int>(std::clamp(number_of(v.find("octaves"), base.octaves), 1.0, 10.0));
    base.noise_height = std::clamp(number_of(v.find("noise_height"), base.noise_height), 0.0, 1000.0);
    base.ramp_width = std::clamp(number_of(v.find("ramp_width"), base.ramp_width), 0.0, 1000.0);
    if (const auto* m = v.find("material"); m && m->is_string()) base.layer.material = m->string;
    base.layer.tiling = static_cast<float>(std::clamp(number_of(v.find("tiling"), base.layer.tiling), 0.05, 1000.0));
    base.invert = bool_of(v.find("invert"), false);
    return base;
}

} // namespace

void TerrainTools::load_settings(const json5::Value& value) {
    if (!value.is_object()) return;
    brush_ = brush_from(value, brush_);
    keep_objects = bool_of(value.find("keep_objects"), keep_objects);
    if (const auto* geodata = value.find("geodata")) load_geodata_settings(*geodata);
}

// The window

std::string TerrainTools::tile_line() {
    if (!cursor_) return tr("The brush is not over the ground.");
    const auto* tile = tiles_.get(cursor_->tile_x, cursor_->tile_z);
    if (!tile) return trf("Tile %d, %d: no ground of the project or the route here.", cursor_->tile_x, cursor_->tile_z);
    const auto& levels = tile->min_max.levels;
    if (levels.empty() || levels.back().empty())
        return trf("Tile %d, %d, the ground at %.2f m.", cursor_->tile_x, cursor_->tile_z, cursor_height_);
    const auto& range = levels.back().front();
    return trf("Tile %d, %d: heights %.1f to %.1f m, %zu layers; the ground under the brush at %.2f m.", cursor_->tile_x, cursor_->tile_z,
               tile->floor + tile->step * range[0], tile->floor + tile->step * range[1], tile->layers.size(), cursor_height_);
}

std::string TerrainTools::status() const {
    const auto count = unsaved();
    if (geodata_busy()) return tr("ground: loading the relief from elevation data");
    if (import_) return tr("ground: a heightmap shown, not applied");
    if (count > 0) return trf("ground: %zu tiles not saved", count);
    return {};
}

// What the brush paints with, the covers to choose from, the tile filled.
void TerrainTools::cover_ui() {
    namespace look = ui::look;
    const auto* cover = covers_.find(brush_.layer.material);
    const float side = ImGui::GetTextLineHeightWithSpacing() * 2.0f + ImGui::GetFrameHeight();
    covers_.draw_picture(cover, side);
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(cover ? GroundCovers::shown_name(*cover).c_str() : brush_.layer.material.empty() ? tr("No cover chosen") : brush_.layer.material.c_str());
    ImGui::TextDisabled("%s", tr("A repeat every"));
    ImGui::PopTextWrapPos();
    auto tiling = brush_.layer.tiling;
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::SliderFloat("##terrain_tiling", &tiling, 0.25f, 100.0f, tr("%.1f m"), ImGuiSliderFlags_Logarithmic)) {
        brush_.layer.tiling = tiling;
        tilings_[core::fold_case(brush_.layer.material)] = tiling;
    }
    ImGui::EndGroup();
    if (auto chosen = brush_.layer.material; covers_.draw_tiles("##terrain_covers", chosen, 3.0f)) choose_cover(chosen);
    if (ImGui::BeginDragDropTarget()) {
        if (const auto* dropped = ImGui::AcceptDragDropPayload(material_payload)) choose_cover(std::string(static_cast<const char*>(dropped->Data), static_cast<std::size_t>(dropped->DataSize)));
        ImGui::EndDragDropTarget();
    }
    const auto& items = covers_.items();
    if (covers_.listed() && std::none_of(items.begin(), items.end(), [](const GroundCoverItem& item) { return item.own && !item.grid; }))
        ui::wrapped_hint(tr("Drop a picture here: it becomes a cover"));
    if (look::button(look::Icon::plus, tr("Add a picture...")) && frame_.bridge && frame_.bridge->open_files) {
        if (const auto files = frame_.bridge->open_files(tr("Pictures"), "*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.ace"); !files.empty()) {
            std::string error;
            if (const auto first = covers_.bring(files, false, error); !first.empty()) choose_cover(first);
            last_result_ = error;
        }
    }
    const auto target = tile_in_view();
    const auto label = target ? trf("Fill tile %d, %d", target->first, target->second) : std::string(tr("Fill the tile"));
    ui::same_line_for(label.c_str());
    ImGui::BeginDisabled(!target || brush_.layer.material.empty());
    if (look::button(look::Icon::terrain, label.c_str())) {
        const auto result = fill_tile(target->first, target->second, brush_.layer);
        last_result_ = !result.error.empty() ? result.error : result.changed ? std::string() : std::string(tr("The tile is covered so already."));
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) fill_shown_ = target;
    if (bool all = covers_.all(); ui::wrapped_checkbox(tr("All the project's materials"), &all)) covers_.set_all(all);
    ImGui::Separator();
}

void TerrainTools::brush_settings_ui() {
    // The brushes as buttons, each a row's room.
    for (std::size_t i = 0; i < brush_kind_count; ++i) {
        const auto kind = static_cast<BrushKind>(i);
        const char* label = tr(brush_name(kind));
        if (i > 0) ui::same_line_for(label);
        const bool on = brush_.kind == kind;
        if (ui::look::button(ui::look::Icon::none, label, {.selected = on})) brush_.kind = kind;
    }
    ImGui::Spacing();
    if (brush_.kind == BrushKind::paint) cover_ui();
    auto radius = static_cast<float>(brush_.radius);
    if (float_row(tr("Radius ([ and ] in the picture)"), "##terrain_radius", radius, 1.0f, 2000.0f, tr("%.1f m"), true)) brush_.radius = radius;
    auto strength = static_cast<float>(brush_.strength);
    const char* strength_label = tr("Strength");
    std::string what;
    switch (brush_.kind) {
    case BrushKind::raise:
    case BrushKind::lower: what = trf("Strength: a dab moves the ground up to %.2f m", raise_per_dab(brush_) * brush_.strength); break;
    case BrushKind::smooth: what = trf("Strength: a dab's share towards the mean of %d samples each way", smooth_reach(brush_)); break;
    case BrushKind::flatten:
    case BrushKind::set_height: what = tr("Strength: a dab's share of the way to the height"); break;
    case BrushKind::noise: what = tr("Strength: how much of the noise's height"); break;
    case BrushKind::ramp: what = tr("Strength: how much of the way to the ramp"); break;
    case BrushKind::paint: what = tr("Strength: how much of the layer"); break;
    case BrushKind::holes: what = tr("Strength: not used (a cell is a hole or not)"); break;
    }
    if (!what.empty()) strength_label = what.c_str();
    if (float_row(strength_label, "##terrain_strength", strength, 0.0f, 1.0f, "%.2f")) brush_.strength = strength;

    // The falloff: its curve and a picture of it.
    row_label(tr("Falloff to the edge"));
    if (ImGui::BeginCombo("##terrain_falloff", tr(falloff_name(brush_.falloff)))) {
        for (std::size_t i = 0; i < brush_falloff_count; ++i) {
            const auto falloff = static_cast<BrushFalloff>(i);
            if (ImGui::Selectable(tr(falloff_name(falloff)), brush_.falloff == falloff)) brush_.falloff = falloff;
        }
        ImGui::EndCombo();
    }
    auto hardness = static_cast<float>(brush_.hardness);
    if (float_row(tr("Full strength within (a share of the radius)"), "##terrain_hardness", hardness, 0.0f, 1.0f, "%.2f"))
        brush_.hardness = hardness;
    {
        const float width = (std::max)(ImGui::GetContentRegionAvail().x, 40.0f), height = ImGui::GetFrameHeight() * 1.6f;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        auto* list = ImGui::GetWindowDrawList();
        list->AddRectFilled(at, {at.x + width, at.y + height}, ImGui::GetColorU32(ImGuiCol_FrameBg));
        ImVec2 last{};
        constexpr int steps = 48;
        for (int i = 0; i <= steps; ++i) {
            const double t = static_cast<double>(i) / steps;
            const auto w = static_cast<float>(brush_weight(brush_, t * brush_.radius * 0.9999));
            const ImVec2 p{at.x + width * static_cast<float>(t), at.y + height - 2.0f - (height - 4.0f) * w};
            if (i > 0) list->AddLine(last, p, ImGui::GetColorU32(ImGuiCol_PlotLines), 2.0f);
            last = p;
        }
        ImGui::Dummy({width, height});
    }
    auto spacing = static_cast<float>(brush_.spacing);
    if (float_row(tr("Spacing of the dabs (a share of the radius)"), "##terrain_spacing", spacing, 0.05f, 2.0f, "%.2f")) brush_.spacing = spacing;

    // What this brush has of its own.
    switch (brush_.kind) {
    case BrushKind::set_height:
        double_row(tr("The height, m"), "##terrain_height", brush_.height, 0.5, "%.2f");
        if (cursor_ && ImGui::Button(tr("The height under the brush"))) brush_.height = cursor_height_;
        break;
    case BrushKind::flatten: ui::wrapped_hint(tr("The ground goes to the height where the stroke began.")); break;
    case BrushKind::noise: {
        int seed = static_cast<int>(brush_.seed & 0x7fffffff);
        row_label(tr("Seed (the same seed, the same noise)"));
        if (ImGui::InputInt("##terrain_seed", &seed)) brush_.seed = static_cast<std::uint32_t>((std::max)(seed, 0));
        auto size = static_cast<float>(brush_.noise_size);
        if (float_row(tr("The largest hills' size"), "##terrain_noise_size", size, 2.0f, 2000.0f, tr("%.1f m"), true)) brush_.noise_size = size;
        row_label(tr("Octaves (smaller and smaller detail)"));
        ImGui::SliderInt("##terrain_octaves", &brush_.octaves, 1, 8);
        auto amplitude = static_cast<float>(brush_.noise_height);
        if (float_row(tr("Up and down at most"), "##terrain_noise_height", amplitude, 0.1f, 200.0f, tr("%.1f m"), true))
            brush_.noise_height = amplitude;
        break;
    }
    case BrushKind::ramp: {
        auto width = static_cast<float>(brush_.ramp_width);
        if (float_row(tr("The ramp's top width"), "##terrain_ramp_width", width, 0.0f, 200.0f, tr("%.1f m"))) brush_.ramp_width = width;
        ui::wrapped_hint(tr("Press where the ramp begins, let go where it ends."));
        break;
    }
    case BrushKind::holes: ui::wrapped_hint(tr("Cuts holes in the ground (tunnels' mouths); Ctrl fills them.")); break;
    default: break;
    }
    ImGui::Spacing();
    ui::wrapped_checkbox(tr("Keep objects on the ground"), &keep_objects);
    ui::wrapped_hint(tr("Ctrl: the opposite; Shift: smooth; Esc: the stroke dropped."));
}

void TerrainTools::import_ui() {
    auto& u = *ui_;
    auto& s = u.settings;
    row_label(tr("File (a path, or in the project)"));
    (void)file_field(frame_.bridge, "##terrain_import_file", u.file, sizeof u.file, tr("Height map"), "*.png;*.raw;*.r16");
    {
        const std::string name(u.file);
        auto lower = name;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (lower.ends_with(".raw") || lower.ends_with(".r16")) s.format = HeightmapFormat::raw16;
        else if (lower.ends_with(".png")) s.format = HeightmapFormat::png16;
    }
    int format = static_cast<int>(s.format);
    ImGui::RadioButton(tr("PNG, 16-bit grey"), &format, 0);
    ui::same_line_for(tr("RAW, 16-bit"));
    ImGui::RadioButton(tr("RAW, 16-bit"), &format, 1);
    s.format = static_cast<HeightmapFormat>(format);
    if (s.format == HeightmapFormat::raw16) {
        row_label(tr("Width and height, pixels (0: a square)"));
        ImGui::InputInt2("##terrain_import_size", &u.width);
        int order = s.big_endian ? 1 : 0;
        ImGui::RadioButton(tr("Low byte first (PC)"), &order, 0);
        ui::same_line_for(tr("High byte first (Mac)"));
        ImGui::RadioButton(tr("High byte first (Mac)"), &order, 1);
        s.big_endian = order == 1;
    }
    int place = s.geographic ? 1 : 0;
    ui::wrapped_text(tr("Where it lies:"));
    ImGui::RadioButton(tr("By the route's coordinates"), &place, 0);
    ui::same_line_for(tr("By latitude and longitude"));
    ImGui::RadioButton(tr("By latitude and longitude"), &place, 1);
    s.geographic = place == 1;
    if (!s.geographic) {
        row_label(tr("Its north-west pixel: the tile (x, z)"));
        int tile[2]{u.corner_tile_x, u.corner_tile_z};
        if (ImGui::InputInt2("##terrain_import_tile", tile)) u.corner_tile_x = tile[0], u.corner_tile_z = tile[1];
        double_row(tr("and metres east in it"), "##terrain_import_x", u.corner_x, 2.0, "%.1f");
        double_row(tr("and metres north in it"), "##terrain_import_z", u.corner_z, 2.0, "%.1f");
        if (cursor_ && ImGui::Button(tr("The corner where the brush is"))) {
            u.corner_tile_x = cursor_->tile_x;
            u.corner_tile_z = cursor_->tile_z;
            u.corner_x = std::round(cursor_->x / 2.0) * 2.0;
            u.corner_z = std::round(cursor_->z / 2.0) * 2.0;
        }
        double_row(tr("Metres between pixels"), "##terrain_import_spacing", s.spacing, 0.5, "%.2f");
        s.spacing = std::clamp(s.spacing, 0.1, 1000.0);
    } else {
        double_row(tr("North edge, latitude (degrees)"), "##terrain_import_north", s.north, 0.01, "%.6f");
        double_row(tr("South edge, latitude (degrees)"), "##terrain_import_south", s.south, 0.01, "%.6f");
        double_row(tr("West edge, longitude (degrees)"), "##terrain_import_west", s.west, 0.01, "%.6f");
        double_row(tr("East edge, longitude (degrees)"), "##terrain_import_east", s.east, 0.01, "%.6f");
    }
    double_row(tr("Metres a unit of the image"), "##terrain_import_multiplier", s.multiplier, 0.001, "%.5f");
    double_row(tr("Plus, metres"), "##terrain_import_offset", s.offset, 1.0, "%.2f");
    ui::wrapped_hint(trf("0 in the image: %.2f m; 65535: %.2f m.", s.offset, s.offset + 65535.0 * s.multiplier).c_str());
    row_label(tr("With the ground there"));
    if (ImGui::BeginCombo("##terrain_import_blend", tr(heightmap_blend_name(s.blend)))) {
        for (std::size_t i = 0; i < heightmap_blend_count; ++i) {
            const auto blend = static_cast<HeightmapBlend>(i);
            if (ImGui::Selectable(tr(heightmap_blend_name(blend)), s.blend == blend)) s.blend = blend;
        }
        ImGui::EndCombo();
    }
    if (s.blend == HeightmapBlend::mask) {
        row_label(tr("Mask (a grey PNG lying as the image: white taken, black kept)"));
        (void)file_field(frame_.bridge, "##terrain_import_mask", u.mask, sizeof u.mask, tr("Mask"), "*.png");
    }
    double_row(tr("Fading in from its edges over, m"), "##terrain_import_feather", s.feather, 1.0, "%.1f");
    s.feather = (std::max)(s.feather, 0.0);
    ui::wrapped_checkbox(tr("Make tiles where there is no ground (of the heightmap's heights)"), &u.make_tiles);

    s.file = project_file(frame_.project, u.file);
    s.mask = project_file(frame_.project, u.mask);
    s.width = static_cast<std::uint32_t>((std::max)(u.width, 0));
    s.height = static_cast<std::uint32_t>((std::max)(u.height, 0));
    s.corner = {u.corner_tile_x * tile_size + u.corner_x, u.corner_tile_z * tile_size + u.corner_z};

    const char* preview = import_ ? tr("Show again") : tr("Preview");
    if (ImGui::Button(preview)) {
        std::string error;
        if (preview_heightmap(s, u.make_tiles, error)) {
            const auto area = import_ ? import_->area() : std::nullopt;
            import_status_ = area ? trf("Shown over %.0f x %.0f m (%u x %u pixels): Apply or Cancel.", area->east - area->west,
                                        area->north - area->south, image_ ? image_->width : 0u, image_ ? image_->height : 0u)
                                  : std::string(tr("Shown: it changed nothing (no ground under it)."));
        } else {
            import_status_ = trf("Not shown: %s", error.c_str());
        }
    }
    ui::same_line_for(tr("Apply"));
    ImGui::BeginDisabled(!import_);
    if (ImGui::Button(tr("Apply"))) {
        const auto result = apply_heightmap(keep_objects);
        import_status_ = result.changed ? trf("Applied to %zu tiles (one step of the undo).", result.tiles) : std::string(tr("Nothing changed."));
    }
    ui::same_line_for(tr("Cancel"));
    if (ImGui::Button(tr("Cancel"))) {
        cancel_heightmap();
        import_status_.clear();
    }
    ImGui::EndDisabled();
    if (!import_status_.empty()) ui::wrapped_text(import_status_.c_str());
    // What Apply takes: the tiles it makes and changes, their memory.
    if (import_) ui::wrapped_text(import_cost().c_str());
}

std::string TerrainTools::import_cost() const {
    if (!import_) return {};
    const auto count = import_->import_count();
    constexpr double mb = 1024.0 * 1024.0;
    return trf("Apply makes %zu new tiles and changes %zu. They take about %.0f MB of memory (%.0f MB more while shown) and %.0f MB of video "
               "memory.",
               count.made, count.changed, count.tile_bytes / mb, count.work_bytes / mb, count.video_bytes / mb);
}

void TerrainTools::draw_window() {
    const bool tool_on = frame_.tool == Tool::terrain;
    const bool chosen = tool_on && last_tool_ != Tool::terrain;
    const bool left = !tool_on && last_tool_ == Tool::terrain;
    last_tool_ = frame_.tool;
    if (chosen) window_open_ = true;
    // Its tab goes with the tool (a heightmap's preview is applied there).
    if (left && !import_) window_open_ = false;
    draw_geodata_map();
    if (!window_open_) return;
    ui::dockable_next_window();
    ImGui::SetNextWindowSize({380.0f, 620.0f}, ImGuiCond_FirstUseEver);
    if (chosen) ImGui::SetNextWindowFocus();
    const std::string title = std::string(tr("Ground")) + "###editor_terrain";
    if (!ImGui::Begin(title.c_str(), &window_open_)) {
        ImGui::End();
        return;
    }
    if (!frame_.world || !frame_.world->active()) {
        ui::wrapped_hint(tr("The ground is edited on the open project's built route (the Edit tab)."));
        ImGui::End();
        return;
    }
    if (!tool_on) ui::wrapped_hint(tr("Choose the Ground tool (T) to use the brushes in the picture."));
    // The modes as buttons, each a row's room: the brushes, adding ground,
    // removing a tile.
    for (std::size_t i = 0; i < std::size(mode_names); ++i) {
        const auto mode = static_cast<TerrainMode>(i);
        const char* label = tr(mode_names[i]);
        if (i > 0) ui::same_line_for(label);
        const bool on = mode_ == mode;
        if (ui::look::button(ui::look::Icon::none, label, {.selected = on})) set_mode(mode);
    }
    if (ui::wrapped_button(tr("Real relief: choose on a map..."))) open_geodata_map();
    ImGui::Separator();
    if (mode_ == TerrainMode::brushes) {
        // Ground with no cover is grey (a new project's): what lays one.
        if (frame_.frame && frame_.frame->edit_camera.valid) {
            const auto& camera = frame_.frame->edit_camera;
            const glm::dvec3 origin{camera.origin.tile_x * tile_size + camera.origin.x, camera.origin.y, camera.origin.tile_z * tile_size + camera.origin.z};
            const glm::dvec3 eye = origin + glm::dvec3(glm::vec3(glm::inverse(camera.view)[3]));
            const auto under = tile_of(eye.x, eye.z);
            if (const auto* tile = tiles_.get(under.first, under.second); tile && tile->layers.empty() && tile->patches.empty())
                ui::look::note(ui::look::Icon::info, tr("The ground here has no cover (grey): the \"Paint a layer\" brush lays a material."),
                               ui::look::Tone::warn);
        }
        brush_settings_ui();
        ImGui::Separator();
        ui::wrapped_text(tile_line().c_str());
    } else if (mode_ == TerrainMode::add_tiles) {
        add_ui();
    } else if (mode_ == TerrainMode::geodata) {
        geodata_ui();
    } else {
        remove_ui();
    }
    if (mode_ != TerrainMode::brushes && !tiles_result_.empty()) ui::wrapped_text(tiles_result_.c_str());
    const auto count = unsaved();
    if (count > 0) {
        ui::wrapped_text(trf("%zu tiles changed and not saved (Ctrl+S saves them with the scenes).", count).c_str());
    }
    if (mode_ == TerrainMode::remove_tiles) trash_ui();
    if (mode_ == TerrainMode::brushes && !last_result_.empty()) ui::wrapped_hint(last_result_.c_str());
    ImGui::Spacing();
    if (ImGui::CollapsingHeader(tr("Import a heightmap"))) import_ui();
    ImGui::End();
}

// MCP

void TerrainTools::add_tools(mcp::Endpoint& endpoint) {
    using mcp::enum_schema;
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto off = [this]() -> std::optional<mcp::ToolResult> {
        if (!frame_.world || !frame_.world->active()) return mcp::text_result("the live world is off: open the project whose built route the game shows", true);
        if (frame_.world->stepping() || edit_) return mcp::text_result("a gesture is under way in the editor: try again", true);
        return std::nullopt;
    };
    std::vector<std::string> kinds, falloffs, blends;
    for (std::size_t i = 0; i < brush_kind_count; ++i) kinds.emplace_back(brush_key(static_cast<BrushKind>(i)));
    for (std::size_t i = 0; i < brush_falloff_count; ++i) falloffs.emplace_back(falloff_key(static_cast<BrushFalloff>(i)));
    for (std::size_t i = 0; i < heightmap_blend_count; ++i) blends.emplace_back(heightmap_blend_key(static_cast<HeightmapBlend>(i)));
    const auto points_schema = typed_schema("array", "Route places, each {tile_x, tile_z, x, z}: x metres east and z north of the tile's centre.");
    add_geodata_tool(endpoint);

    endpoint.add_tool({
        .name = "terrain_heights",
        .title = "The ground's heights",
        .description = "The ground's height at route places as the editor has it (the project's own tiles, edits not saved "
                       "included; elsewhere the game's ground), whether a hole is there and whether the tile is the project's own. "
                       "points: [{tile_x, tile_z, x, z}].",
        .input_schema = object_schema({{"points", points_schema}}, {"points"}),
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                const auto* points = args.find("points");
                if (!points || !points->is_array()) return reply(mcp::text_result("points: an array of {tile_x, tile_z, x, z} is needed", true));
                std::vector<json5::Value> out;
                for (const auto& item : points->items) {
                    const auto point = point_from(item);
                    if (!point) {
                        out.push_back(mcp::null_value());
                        continue;
                    }
                    auto value = place_value(*point);
                    const auto place = route_position(*point);
                    const bool own = frame_.world && frame_.world->active() && tiles_.get(place.tile_x, place.tile_z);
                    std::optional<double> height;
                    if (own) height = grid_height([this](const std::int64_t c, const std::int64_t r) { return tiles_.sample(c, r); }, *point);
                    else if (frame_.bridge && frame_.bridge->ground_at)
                        if (const auto hit = frame_.bridge->ground_at(place)) height = hit->place.y;
                    mcp::set_member(value, "height", height ? mcp::number_value(*height) : mcp::null_value());
                    mcp::set_member(value, "hole", mcp::boolean_value(own && tiles_.hole(*point)));
                    mcp::set_member(value, "own", mcp::boolean_value(own));
                    out.push_back(std::move(value));
                }
                reply(mcp::text_result(json5::write(mcp::array_value(std::move(out)), {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "terrain_stroke",
        .title = "A brush's stroke on the ground",
        .description = "One stroke of a terrain brush (docs/editor.md 3.3) along route places, one step of the undo (\"MCP: ...\"). "
                       "brush: raise, lower, smooth, flatten (to the first point's height), set_height (height), noise (seed, "
                       "noise_size, octaves, noise_height), ramp (from the first point to the last, ramp_width its top), paint "
                       "(material: a .material.json5 of the route, tiling), holes. radius m, strength 0..1, falloff, hardness (the "
                       "share of the radius at full strength), spacing (between dabs, a share of the radius), invert (lower, rub "
                       "out, fill). Settings left out: the Ground window's. keep_objects: objects standing on the ground follow it "
                       "(default: the window's tick box). The project's tiles change in memory: objects_history save writes them.",
        .input_schema = object_schema({{"brush", enum_schema(kinds, "The brush.")},
                                       {"points", points_schema},
                                       {"radius", typed_schema("number", "Metres.")},
                                       {"strength", typed_schema("number", "0..1.")},
                                       {"falloff", enum_schema(falloffs, "The falloff's curve.")},
                                       {"hardness", typed_schema("number", "0..1: the share of the radius at full strength.")},
                                       {"spacing", typed_schema("number", "Between dabs, a share of the radius.")},
                                       {"height", typed_schema("number", "set_height: metres.")},
                                       {"seed", typed_schema("integer", "noise: its seed.")},
                                       {"noise_size", typed_schema("number", "noise: the largest feature, metres.")},
                                       {"octaves", typed_schema("integer", "noise: 1..10.")},
                                       {"noise_height", typed_schema("number", "noise: up and down at most, metres.")},
                                       {"ramp_width", typed_schema("number", "ramp: its top's width, metres.")},
                                       {"material", typed_schema("string", "paint: the layer's material.")},
                                       {"tiling", typed_schema("number", "paint: metres a repeat of its textures.")},
                                       {"invert", typed_schema("boolean", "The opposite.")},
                                       {"keep_objects", typed_schema("boolean", "Objects on the ground follow it.")}},
                                      {"brush", "points"}),
        .changes = true,
        .call =
            [this, off](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                if (!brush_of(string_of(args.find("brush")))) return reply(mcp::text_result("brush: one of raise, lower, smooth, ...", true));
                const auto* points = args.find("points");
                std::vector<RoutePoint> path;
                if (points && points->is_array())
                    for (const auto& item : points->items)
                        if (const auto point = point_from(item)) path.push_back(*point);
                if (path.empty()) return reply(mcp::text_result("points: at least one {tile_x, tile_z, x, z}", true));
                const auto brush = brush_from(args, brush_);
                if (brush.kind == BrushKind::ramp && path.size() < 2) return reply(mcp::text_result("a ramp needs two points", true));
                if (brush.kind == BrushKind::paint && brush.layer.material.empty()) return reply(mcp::text_result("paint: material is needed", true));
                frame_.world->set_step_prefix("MCP: ");
                const auto result = stroke(brush, path, bool_of(args.find("keep_objects"), keep_objects), tr(brush_name(brush.kind)));
                frame_.world->set_step_prefix({});
                if (!result.error.empty()) return reply(mcp::text_result(result.error, true));
                auto& undo = frame_.world->undo();
                reply(mcp::text_result(json5::write(mcp::object_value({{"changed", mcp::boolean_value(result.changed)},
                                                                       {"dabs", mcp::number_value(static_cast<double>(result.dabs))},
                                                                       {"tiles", mcp::number_value(static_cast<double>(result.tiles))},
                                                                       {"objects_moved", mcp::number_value(static_cast<double>(result.objects_moved))},
                                                                       {"objects_fixed", mcp::number_value(static_cast<double>(result.objects_fixed))},
                                                                       {"tiles_full", mcp::number_value(static_cast<double>(result.full_tiles))},
                                                                       {"unsaved_tiles", mcp::number_value(static_cast<double>(unsaved()))},
                                                                       {"undo_next", mcp::string_value(undo.undo_name())}}),
                                                    {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "terrain_import",
        .title = "Import a heightmap",
        .description = "A heightmap over the ground (docs/editor.md 3.3): action preview shows it (the game draws it, nothing "
                       "kept), apply makes it one step of the undo (with the settings given, previewed first when not shown "
                       "yet), cancel drops the preview. file: a PNG (16-bit grey) or RAW16 (width, height, big_endian), a path "
                       "or in the project. Placed by the route (tile_x, tile_z, x, z of its north-west pixel, spacing metres "
                       "between pixels) or, geographic true, by north, south, west, east (degrees: the edge pixels' centres). "
                       "A pixel's height: multiplier * value + offset. blend: replace, add, max, min, mask (mask: a grey PNG, "
                       "white taken); feather: metres in from the edges over which it fades in. make_tiles: tiles where "
                       "there is no ground, filled with the heightmap's heights as they are whatever the blend (default "
                       "true). 256 tiles at most. The preview's answer says the tiles made and changed and their memory.",
        .input_schema = object_schema({{"action", enum_schema({"preview", "apply", "cancel"}, "What to do.")},
                                       {"file", typed_schema("string", "The heightmap.")},
                                       {"format", enum_schema({"png16", "raw16"}, "By the file's extension when left out.")},
                                       {"width", typed_schema("integer", "RAW16: pixels.")},
                                       {"height", typed_schema("integer", "RAW16: pixels.")},
                                       {"big_endian", typed_schema("boolean", "RAW16: high byte first.")},
                                       {"geographic", typed_schema("boolean", "Placed by latitude and longitude.")},
                                       {"tile_x", typed_schema("integer", "Its north-west pixel's tile.")},
                                       {"tile_z", typed_schema("integer", "Its north-west pixel's tile.")},
                                       {"x", typed_schema("number", "Its north-west pixel, metres east in the tile.")},
                                       {"z", typed_schema("number", "Its north-west pixel, metres north in the tile.")},
                                       {"spacing", typed_schema("number", "Metres between pixels.")},
                                       {"north", typed_schema("number", "Degrees.")},
                                       {"south", typed_schema("number", "Degrees.")},
                                       {"west", typed_schema("number", "Degrees.")},
                                       {"east", typed_schema("number", "Degrees.")},
                                       {"multiplier", typed_schema("number", "Metres a unit.")},
                                       {"offset", typed_schema("number", "Metres.")},
                                       {"blend", enum_schema(blends, "With the ground there.")},
                                       {"mask", typed_schema("string", "blend mask: the mask's PNG.")},
                                       {"feather", typed_schema("number", "Metres.")},
                                       {"make_tiles", typed_schema("boolean", "Tiles where there is no ground, of the heightmap's heights.")},
                                       {"keep_objects", typed_schema("boolean", "Objects on the ground follow it.")}},
                                      {"action"}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!frame_.world || !frame_.world->active()) return reply(mcp::text_result("the live world is off", true));
                if (edit_) return reply(mcp::text_result("a stroke is under way in the editor: try again", true));
                const auto action = string_of(args.find("action"));
                if (action == "cancel") {
                    if (!import_) return reply(mcp::text_result("no preview to cancel", true));
                    cancel_heightmap();
                    return reply(mcp::text_result("cancelled"));
                }
                if (action != "preview" && action != "apply") return reply(mcp::text_result("action: preview, apply or cancel", true));
                if (args.find("file")) {
                    HeightmapSettings s;
                    const auto file = string_of(args.find("file"));
                    s.file = project_file(frame_.project, file);
                    auto lower = file;
                    std::transform(lower.begin(), lower.end(), lower.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    s.format = string_of(args.find("format")) == "raw16" || (!args.find("format") && !lower.ends_with(".png")) ? HeightmapFormat::raw16
                                                                                                                               : HeightmapFormat::png16;
                    s.width = static_cast<std::uint32_t>(std::clamp(number_of(args.find("width"), 0), 0.0, 1e6));
                    s.height = static_cast<std::uint32_t>(std::clamp(number_of(args.find("height"), 0), 0.0, 1e6));
                    s.big_endian = bool_of(args.find("big_endian"), false);
                    s.geographic = bool_of(args.find("geographic"), false);
                    s.corner = {number_of(args.find("tile_x"), 0) * tile_size + number_of(args.find("x"), 0),
                                number_of(args.find("tile_z"), 0) * tile_size + number_of(args.find("z"), 0)};
                    s.spacing = std::clamp(number_of(args.find("spacing"), 2.0), 0.1, 1000.0);
                    s.north = number_of(args.find("north"), 0);
                    s.south = number_of(args.find("south"), 0);
                    s.west = number_of(args.find("west"), 0);
                    s.east = number_of(args.find("east"), 0);
                    s.multiplier = number_of(args.find("multiplier"), 0.01);
                    s.offset = number_of(args.find("offset"), 0);
                    if (const auto blend = heightmap_blend_of(string_of(args.find("blend")))) s.blend = *blend;
                    s.mask = project_file(frame_.project, string_of(args.find("mask")));
                    s.feather = (std::max)(number_of(args.find("feather"), 0), 0.0);
                    if (!import_ && frame_.world->stepping()) return reply(mcp::text_result("a gesture is under way in the editor: try again", true));
                    std::string error;
                    if (!preview_heightmap(s, bool_of(args.find("make_tiles"), true), error)) return reply(mcp::text_result("not shown: " + error, true));
                } else if (!import_) {
                    return reply(mcp::text_result("file is needed (no preview shown)", true));
                }
                if (action == "preview") {
                    const auto area = import_->area();
                    json5::Value out = mcp::object_value({{"shown", mcp::boolean_value(true)}});
                    if (area)
                        mcp::set_member(out, "area", mcp::object_value({{"west", mcp::number_value(area->west)},
                                                                        {"south", mcp::number_value(area->south)},
                                                                        {"east", mcp::number_value(area->east)},
                                                                        {"north", mcp::number_value(area->north)}}));
                    const auto count = import_->import_count();
                    constexpr double mb = 1024.0 * 1024.0;
                    mcp::set_member(out, "tiles_made", mcp::number_value(static_cast<double>(count.made)));
                    mcp::set_member(out, "tiles_changed", mcp::number_value(static_cast<double>(count.changed)));
                    mcp::set_member(out, "memory_mb", mcp::number_value(std::round(count.tile_bytes / mb * 10.0) / 10.0));
                    mcp::set_member(out, "memory_while_shown_mb", mcp::number_value(std::round(count.work_bytes / mb * 10.0) / 10.0));
                    mcp::set_member(out, "video_memory_mb", mcp::number_value(std::round(count.video_bytes / mb * 10.0) / 10.0));
                    return reply(mcp::text_result(json5::write(out, {.strict = true})));
                }
                frame_.world->set_step_prefix("MCP: ");
                const auto result = apply_heightmap(bool_of(args.find("keep_objects"), keep_objects));
                frame_.world->set_step_prefix({});
                reply(mcp::text_result(json5::write(mcp::object_value({{"changed", mcp::boolean_value(result.changed)},
                                                                       {"tiles", mcp::number_value(static_cast<double>(result.tiles))},
                                                                       {"objects_moved", mcp::number_value(static_cast<double>(result.objects_moved))},
                                                                       {"unsaved_tiles", mcp::number_value(static_cast<double>(unsaved()))},
                                                                       {"undo_next", mcp::string_value(frame_.world->undo().undo_name())}}),
                                                    {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "terrain_add_tiles",
        .title = "Add ground (tiles)",
        .description = "Makes a tile of ground (2048 m) at each of tiles where there is none (docs/editor.md 3.3, \"Add ground\"), one "
                       "step of the undo (\"MCP: ...\"). A new tile joins the ground beside it: an edge it shares with a tile of ground "
                       "takes that tile's heights point for point; an edge with no ground beside it goes to height (eased from a corner "
                       "held by ground over 512 m); inside, a smooth fill between its edges (Laplace), leaving an edge shared with ground "
                       "at that ground's slope (no crease in the light). A tile with no ground beside it is flat at height. The tiles "
                       "given together are filled as one. Each is covered with the ground most of the edges it shares with ground have "
                       "(a corner's with no edge shared), else its nearest new neighbour's, else the project's new ground "
                       "(terrain_new_ground): covers says which, from_beside false for the last. height: metres (default: the Ground "
                       "window's). 64 tiles at most, 32 tiles a side. The project's tiles change in memory: objects_history save "
                       "writes them.",
        .input_schema = object_schema({{"tiles", typed_schema("array", "The tiles, each {tile_x, tile_z}.")},
                                       {"height", typed_schema("number", "Metres: the new tile's height (where no ground is beside it).")}},
                                      {"tiles"}),
        .changes = true,
        .call =
            [this, off](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                if (import_) return reply(mcp::text_result("a heightmap's preview is shown: apply or cancel it first", true));
                const auto* list = args.find("tiles");
                std::vector<TerrainKey> keys;
                if (list && list->is_array())
                    for (const auto& item : list->items)
                        if (item.is_object() && item.find("tile_x") && item.find("tile_z"))
                            keys.emplace_back(static_cast<std::int32_t>(number_of(item.find("tile_x"), 0)), static_cast<std::int32_t>(number_of(item.find("tile_z"), 0)));
                if (keys.empty()) return reply(mcp::text_result("tiles: at least one {tile_x, tile_z}", true));
                std::size_t had_ground = 0;
                for (const auto& [x, z] : keys)
                    if (has_ground(x, z)) ++had_ground;
                const double height = number_of(args.find("height"), new_tile_height);
                frame_.world->set_step_prefix("MCP: ");
                const auto result = add_tiles(keys, height);
                frame_.world->set_step_prefix({});
                if (!result.error.empty()) return reply(mcp::text_result(result.error, true));
                constexpr double mb = 1024.0 * 1024.0;
                const auto made = static_cast<double>(result.tiles);
                std::vector<json5::Value> covers;
                for (const auto& [key, cover] : last_covers_)
                    covers.push_back(mcp::object_value({{"tile_x", mcp::number_value(key.first)},
                                                        {"tile_z", mcp::number_value(key.second)},
                                                        {"ground", mcp::string_value(cover.name)},
                                                        {"from_beside", mcp::boolean_value(cover.from_beside)}}));
                reply(mcp::text_result(json5::write(
                    mcp::object_value({{"made", mcp::number_value(made)},
                                       {"covers", mcp::array_value(std::move(covers))},
                                       {"had_ground", mcp::number_value(static_cast<double>(had_ground))},
                                       {"height", mcp::number_value(height)},
                                       {"memory_mb", mcp::number_value(std::round(made * static_cast<double>(tile_memory()) / mb * 10.0) / 10.0)},
                                       {"video_memory_mb", mcp::number_value(std::round(made * static_cast<double>(tile_video_memory) / mb * 10.0) / 10.0)},
                                       {"unsaved_tiles", mcp::number_value(static_cast<double>(unsaved()))},
                                       {"undo_next", mcp::string_value(frame_.world->undo().undo_name())}}),
                    {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "terrain_remove_tile",
        .title = "Remove a tile of ground",
        .description = "Removes a tile's ground (docs/editor.md 3.3, \"Remove a tile\"), one step of the undo (\"MCP: ...\"); refused "
                       "while objects (its scene's, or the track scene's standing on it) or track are on it: why says so. Saved, its "
                       "files (Terrain/<x>_<z>.*, and its MSTS tile in Content/TILES) are moved into the project's trash "
                       "(Trash/<date> <time> <x>_<z>/, terrain_trash) and the next build leaves the route no ground there; the tiles "
                       "beside it keep their edges. check true: only says what is on it.",
        .input_schema = object_schema({{"tile_x", typed_schema("integer", "The tile.")},
                                       {"tile_z", typed_schema("integer", "The tile.")},
                                       {"check", typed_schema("boolean", "Only look: what is on it, whether it may be removed.")}},
                                      {"tile_x", "tile_z"}),
        .changes = true,
        .call =
            [this, off](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                if (import_) return reply(mcp::text_result("a heightmap's preview is shown: apply or cancel it first", true));
                if (!args.find("tile_x") || !args.find("tile_z")) return reply(mcp::text_result("tile_x and tile_z are needed", true));
                const auto x = static_cast<std::int32_t>(number_of(args.find("tile_x"), 0));
                const auto z = static_cast<std::int32_t>(number_of(args.find("tile_z"), 0));
                const auto contents = tile_contents(x, z);
                const auto why = why_kept(x, z, contents);
                bool removed = false;
                if (!bool_of(args.find("check"), false) && why.empty()) {
                    frame_.world->set_step_prefix("MCP: ");
                    const auto result = remove_tile(x, z);
                    frame_.world->set_step_prefix({});
                    if (!result.error.empty()) return reply(mcp::text_result(result.error, true));
                    removed = result.changed;
                }
                reply(mcp::text_result(json5::write(mcp::object_value({{"removed", mcp::boolean_value(removed)},
                                                                       {"ground", mcp::boolean_value(contents.ground)},
                                                                       {"objects", mcp::number_value(static_cast<double>(contents.objects))},
                                                                       {"track", mcp::boolean_value(contents.track)},
                                                                       {"planted", mcp::number_value(static_cast<double>(contents.planted))},
                                                                       {"why", mcp::string_value(why)},
                                                                       {"unsaved_tiles", mcp::number_value(static_cast<double>(unsaved()))},
                                                                       {"undo_next", mcp::string_value(frame_.world->undo().undo_name())}}),
                                                    {.strict = true})));
            },
    });

    // The trash.
    const auto trash_list = [this] {
        std::vector<json5::Value> items;
        for (const auto& item : trash()) {
            std::vector<json5::Value> files;
            for (const auto& file : item.files) files.push_back(mcp::string_value(file));
            items.push_back(mcp::object_value({{"item", mcp::string_value(core::path_text(item.folder.filename()))},
                                               {"tile_x", mcp::number_value(item.tile.first)},
                                               {"tile_z", mcp::number_value(item.tile.second)},
                                               {"removed", mcp::string_value(item.removed)},
                                               {"files", mcp::array_value(std::move(files))}}));
        }
        return mcp::array_value(std::move(items));
    };
    endpoint.add_tool({
        .name = "terrain_trash",
        .title = "The trash: removed tiles",
        .description = "The project's trash (docs/editor.md, \"The trash\"): each tile a saved removal took away, the latest first: item "
                       "(its folder in the project's Trash/, the name terrain_trash_restore and terrain_trash_delete take), the tile, "
                       "when it was saved away, its files (relative to the project, where they go back). Read from the disk: kept "
                       "after a restart.",
        .input_schema = object_schema({}),
        .call =
            [this, trash_list](const json5::Value&, const mcp::Reply& reply) {
                if (!frame_.project) return reply(mcp::text_result("no project is open", true));
                reply(mcp::text_result(json5::write(mcp::object_value({{"items", trash_list()}}), {.strict = true})));
            },
    });
    endpoint.add_tool({
        .name = "terrain_trash_restore",
        .title = "Put a removed tile back",
        .description = "Puts a tile of the trash back (the Ground window's \"Put back\"): its files moved back where they were, the tile read "
                       "again and shown (an MSTS tile alone: once the route is built again). Refused, why in the message, where there is "
                       "ground in its place again (the editor's, unsaved too, or the project's files) or its place has changes not saved. "
                       "Not a step of the undo. item: terrain_trash's.",
        .input_schema = object_schema({{"item", typed_schema("string", "The trash's item (its folder's name).")}}, {"item"}),
        .changes = true,
        .call =
            [this, off, trash_list](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                std::string message;
                const bool restored = restore_trashed(string_of(args.find("item")), message);
                reply(mcp::text_result(json5::write(mcp::object_value({{"restored", mcp::boolean_value(restored)},
                                                                       {"message", mcp::string_value(message)},
                                                                       {"items", trash_list()}}),
                                                    {.strict = true}),
                                       !restored));
            },
    });
    endpoint.add_tool({
        .name = "terrain_trash_delete",
        .title = "Delete a removed tile for good",
        .description = "Deletes a tile of the trash for good (the Ground window's \"Delete for good\", asked there first): its folder in "
                       "Trash/ erased, it can no longer be put back. confirm must be true. item: terrain_trash's.",
        .input_schema = object_schema({{"item", typed_schema("string", "The trash's item (its folder's name).")},
                                       {"confirm", typed_schema("boolean", "true: yes, for good.")}},
                                      {"item", "confirm"}),
        .changes = true,
        .call =
            [this, trash_list](const json5::Value& args, const mcp::Reply& reply) {
                if (!frame_.project) return reply(mcp::text_result("no project is open", true));
                if (!bool_of(args.find("confirm"), false)) return reply(mcp::text_result("confirm: true is needed to delete for good", true));
                std::string message;
                const bool deleted = delete_trashed(string_of(args.find("item")), message);
                reply(mcp::text_result(json5::write(mcp::object_value({{"deleted", mcp::boolean_value(deleted)},
                                                                       {"message", mcp::string_value(message)},
                                                                       {"items", trash_list()}}),
                                                    {.strict = true}),
                                       !deleted));
            },
    });
    endpoint.add_tool({
        .name = "terrain_covers",
        .title = "The ground's covers",
        .description = "What the paint brush and terrain_fill lay (docs/editor.md 3.3): the project's covers' folder (Content/Ground: a picture "
                       "put there is a cover at once, its material written beside it), TERRTEX's materials and those the ground has; all true: "
                       "every shared material. add: pictures from the disk copied into the folder, each a cover (a set by its names, "
                       "moss_color.png with moss_normal.png, is one), one step of the undo. choose: the brush paints with it. Replies with "
                       "folder, covers (material, name, picture, tiling, own, grid, error), added, brush.",
        .input_schema = object_schema({{"add", typed_schema("array", "Files' paths.")},
                                       {"choose", typed_schema("string", "A cover's material: the brush's.")},
                                       {"all", typed_schema("boolean", "Every shared material of the project.")}}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!frame_.project) return reply(mcp::text_result("no project is open", true));
                if (const auto* all = args.find("all"); all && all->is_boolean()) covers_.set_all(all->boolean);
                std::string added;
                if (const auto* add = args.find("add"); add && add->is_array()) {
                    std::vector<fs::path> files;
                    for (const auto& file : add->items)
                        if (file.is_string()) files.push_back(core::utf8_path(file.string));
                    std::string error;
                    added = covers_.bring(files, true, error);
                    if (added.empty()) return reply(mcp::text_result(error, true));
                    choose_cover(added);
                } else {
                    covers_.read_now();
                }
                if (const auto wanted = string_of(args.find("choose")); !wanted.empty()) {
                    const auto* cover = covers_.find(wanted);
                    if (!cover) return reply(mcp::text_result("no such cover: " + wanted, true));
                    choose_cover(cover->source);
                }
                std::vector<json5::Value> list;
                for (const auto& cover : covers_.items()) {
                    auto value = mcp::object_value({{"material", mcp::string_value(cover.source)},
                                                    {"name", mcp::string_value(cover.name)},
                                                    {"picture", mcp::string_value(core::path_text(cover.picture))},
                                                    {"tiling", mcp::number_value(tiling_of(cover.source))},
                                                    {"own", mcp::boolean_value(cover.own)},
                                                    {"grid", mcp::boolean_value(cover.grid)}});
                    if (!cover.error.empty()) mcp::set_member(value, "error", mcp::string_value(cover.error));
                    list.push_back(std::move(value));
                }
                reply(mcp::text_result(json5::write(mcp::object_value({{"folder", mcp::string_value(core::path_text(frame_.project->ground()))},
                                                                       {"covers", mcp::array_value(std::move(list))},
                                                                       {"added", mcp::string_value(added)},
                                                                       {"brush", mcp::object_value({{"material", mcp::string_value(brush_.layer.material)},
                                                                                                    {"tiling", mcp::number_value(brush_.layer.tiling)}})}}),
                                                    {.strict = true})));
            },
    });
    endpoint.add_tool({
        .name = "terrain_fill",
        .title = "Fill a tile with a cover",
        .description = "Covers a whole tile with one material (docs/editor.md 3.3), over what was painted there; its heights, water and holes stay. "
                       "tile_x, tile_z (default: the tile in the view), material (default: the brush's), tiling (metres a repeat; default: as "
                       "that cover has it). One step of the undo.",
        .input_schema = object_schema({{"tile_x", typed_schema("integer", "The tile's X.")},
                                       {"tile_z", typed_schema("integer", "The tile's Z.")},
                                       {"material", typed_schema("string", "A .material.json5 of the route.")},
                                       {"tiling", typed_schema("number", "Metres a repeat.")}}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                const auto *x = args.find("tile_x"), *z = args.find("tile_z");
                const auto target = x && z && x->is_number() && z->is_number()
                                        ? std::optional(TerrainKey{static_cast<std::int32_t>(x->number), static_cast<std::int32_t>(z->number)})
                                        : tile_in_view();
                if (!target) return reply(mcp::text_result("no ground in the view: give tile_x and tile_z", true));
                assets::TerrainLayer layer{.material = string_of(args.find("material"), brush_.layer.material)};
                layer.tiling = static_cast<float>(std::clamp(number_of(args.find("tiling"), tiling_of(layer.material)), 0.05, 1000.0));
                const auto result = fill_tile(target->first, target->second, layer);
                if (!result.error.empty()) return reply(mcp::text_result(result.error, true));
                reply(mcp::text_result(json5::write(mcp::object_value({{"changed", mcp::boolean_value(result.changed)},
                                                                       {"tile_x", mcp::number_value(target->first)},
                                                                       {"tile_z", mcp::number_value(target->second)},
                                                                       {"material", mcp::string_value(layer.material)},
                                                                       {"tiling", mcp::number_value(layer.tiling)}}),
                                                    {.strict = true})));
            },
    });
    endpoint.add_tool({
        .name = "terrain_new_ground",
        .title = "A new tile's height and ground",
        .description = "What \"Add ground\" gives a new tile, kept in project.json5 (new_ground): height (metres where no ground is "
                       "beside it), and the ground for a tile with no ground beside it: material (a .material.json5 of the route) with "
                       "tiling (metres a repeat), or texture (an MSTS .ace of the route's TERRTEX) with microtexture (default "
                       "microtex.ace). Those given are set (an empty string unsets it; clear true unsets all); none: only read. "
                       "Replies with them, the ground taken when none is set (usual: the one most of the project's tiles have) and "
                       "the height the window uses.",
        .input_schema = object_schema({{"height", typed_schema("number", "Metres.")},
                                       {"material", typed_schema("string", "A .material.json5 of the route; \"\": none.")},
                                       {"tiling", typed_schema("number", "Metres a repeat of the material's textures.")},
                                       {"texture", typed_schema("string", "An MSTS terrain texture (.ace) of the route's TERRTEX; \"\": none.")},
                                       {"microtexture", typed_schema("string", "Its microtexture (.ace of TERRTEX).")},
                                       {"clear", typed_schema("boolean", "Unset all.")}}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!frame_.project) return reply(mcp::text_result("no project is open", true));
                auto ground = bool_of(args.find("clear"), false) ? project::NewGround{} : frame_.project->new_ground;
                if (const auto* h = args.find("height"); h && h->is_number()) ground.height = h->number;
                if (const auto* m = args.find("material"); m && m->is_string()) {
                    ground.material = m->string;
                    if (!m->string.empty()) ground.texture.clear(), ground.microtexture.clear();
                }
                if (const auto* t = args.find("tiling"); t && t->is_number() && t->number > 0.0) ground.tiling = t->number;
                if (const auto* t = args.find("texture"); t && t->is_string()) {
                    ground.texture = t->string;
                    if (!t->string.empty()) ground.material.clear();
                }
                if (const auto* m = args.find("microtexture"); m && m->is_string()) ground.microtexture = m->string;
                if (!(ground == frame_.project->new_ground)) {
                    std::string message;
                    if (!set_new_ground(ground, message)) return reply(mcp::text_result(message, true));
                    if (ground.height) {
                        new_tile_height = *ground.height;
                        height_taken_ = true;
                    }
                }
                const auto& g = frame_.project->new_ground;
                reply(mcp::text_result(
                    json5::write(mcp::object_value({{"height", g.height ? mcp::number_value(*g.height) : mcp::null_value()},
                                                    {"material", mcp::string_value(g.material)},
                                                    {"tiling", mcp::number_value(g.tiling)},
                                                    {"texture", mcp::string_value(g.texture)},
                                                    {"microtexture", mcp::string_value(g.microtexture)},
                                                    {"usual", mcp::string_value(usual_ground().name())},
                                                    {"window_height", mcp::number_value(new_tile_height)}}),
                                 {.strict = true})));
            },
    });
}

} // namespace openrts::editor
