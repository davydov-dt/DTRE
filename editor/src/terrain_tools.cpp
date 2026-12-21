#include "terrain_tools.hpp"

#include <openrts/assets/height_field.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/msts_geo.hpp>
#include <openrts/formats/terrain.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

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

TerrainTools::TerrainTools() : ui_(std::make_unique<ImportUi>()) {
    tiles_.set_source([this](const std::int32_t x, const std::int32_t z) { return load_tile(x, z); });
}

TerrainTools::~TerrainTools() = default;

// The tiles

void TerrainTools::update(const TerrainFrame& frame) {
    frame_ = frame;
    attach();
    // The tool changed (or the tab) during a stroke: it ends there.
    if (edit_ && (frame_.tool != Tool::terrain || frame_.tab != Tab::edit)) end_stroke();
}

void TerrainTools::attach() {
    const bool active = frame_.world && frame_.world->active() && frame_.project;
    const std::string key = active ? core::path_text(frame_.project->root) : std::string();
    const void* route = active && frame_.frame ? frame_.frame->route_content.get() : nullptr;
    if (key == attached_ && route == attached_route_) return;
    // Not in the middle of an edit (its tiles are held): the next frame.
    if (key == attached_ && (edit_ || import_)) return;
    // Another project (or none): its tiles forgotten, the preview dropped.
    if (key != attached_) {
        if (edit_) cancel_stroke();
        if (import_) cancel_heightmap();
        tiles_.clear();
        shown_at_.reset();
    } else {
        // The same project, the route read again (built): the tiles not
        // changed read again when next asked.
        for (const auto& [x, z] : tiles_.keys()) tiles_.forget(x, z);
    }
    attached_ = key;
    attached_route_ = route;
    msts_vfs_.reset();
    msts_field_.reset();
}

// A tile from the project's Terrain sources, else made of the route's MSTS
// tile (it becomes the project's own when saved), else none.
std::shared_ptr<assets::TerrainTile> TerrainTools::load_tile(const std::int32_t tile_x, const std::int32_t tile_z) {
    if (!frame_.project) return nullptr;
    const auto name = std::to_string(tile_x) + "_" + std::to_string(tile_z) + ".terrain.json5";
    const auto folder = frame_.project->terrain();
    const auto read = [](const fs::path& file) -> std::optional<std::string> {
        std::ifstream in(file, std::ios::binary);
        if (!in) return std::nullopt;
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    if (const auto text = read(folder / core::utf8_path(name))) {
        auto imported = assets::import_terrain_tile(*text, name, [&](const std::string_view file) { return read(folder / core::utf8_path(file)); });
        if (!imported.ok()) {
            std::fprintf(stderr, "%s\n", trf("Terrain/%s: %s", name.c_str(), imported.error.c_str()).c_str());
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

std::vector<std::shared_ptr<const assets::TerrainTile>> TerrainTools::edited_tiles() {
    std::vector<std::shared_ptr<const assets::TerrainTile>> out;
    for (const auto& [x, z] : tiles_.unsaved())
        if (auto tile = tiles_.shared(x, z)) out.push_back(std::move(tile));
    return out;
}

std::size_t TerrainTools::unsaved() const {
    return tiles_.unsaved().size();
}

bool TerrainTools::save(std::string& error) {
    if (!frame_.project) return true;
    if (tiles_.unsaved().empty()) return true;
    return tiles_.save(frame_.project->terrain(), error);
}

void TerrainTools::apply_patches(const std::vector<std::string>& patches) {
    for (const auto& change : apply_terrain_patches(tiles_, patches)) push_change(change);
}

// An edit's end: its step, the objects on the ground moved with it.
StrokeResult TerrainTools::finish(std::unique_ptr<TerrainEdit> edit, const bool keep, const std::string& name) {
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
                if (!world->why_fixed(key).empty() || world->model_lamp(key)) {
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
        if (world && world->stepping()) world->cancel();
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
        return;
    }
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
    if (frame_.tool != Tool::terrain || !picture || ImGui::GetIO().WantTextInput) return;
    if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) brush_.radius = (std::max)(1.0, brush_.radius / 1.25);
    if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) brush_.radius = (std::min)(2000.0, brush_.radius * 1.25);
}

BrushMark TerrainTools::mark() const {
    BrushMark mark;
    if (frame_.tool != Tool::terrain || frame_.tab != Tab::edit || !frame_.world || !frame_.world->active() || !cursor_) return mark;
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

// Heightmaps

bool TerrainTools::preview_heightmap(const HeightmapSettings& settings, const bool make_tiles, std::string& error) {
    if (edit_) {
        error = "a stroke is under way";
        return false;
    }
    image_ = read_heightmap(settings, error);
    if (!image_) return false;
    mask_.reset();
    if (settings.blend == HeightmapBlend::mask) {
        mask_ = read_mask(settings.mask, error);
        if (!mask_) return false;
    }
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
    const TerrainEdit::MakeTile make = [offset](const std::int32_t x, const std::int32_t z) {
        return std::make_shared<assets::TerrainTile>(assets::flat_terrain_tile(x, z, offset));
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

// Settings

json5::Value TerrainTools::settings_json() const {
    return mcp::object_value({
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
    if (import_) return tr("ground: a heightmap shown, not applied");
    if (count > 0) return trf("ground: %zu tiles not saved", count);
    return {};
}

void TerrainTools::brush_settings_ui() {
    // The brushes as buttons, each a row's room.
    for (std::size_t i = 0; i < brush_kind_count; ++i) {
        const auto kind = static_cast<BrushKind>(i);
        const char* label = tr(brush_name(kind));
        if (i > 0) ui::same_line_for(label);
        const bool on = brush_.kind == kind;
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(label)) brush_.kind = kind;
        if (on) ImGui::PopStyleColor();
    }
    ImGui::Spacing();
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
        ui::wrapped_hint(tr("Press where the ramp begins and let go where it ends: the ground between goes from one's height to the "
                            "other's, its sides falling off over the radius."));
        break;
    }
    case BrushKind::paint: {
        static char material[512]{};
        if (std::strcmp(material, brush_.layer.material.c_str()) != 0 && !ImGui::IsAnyItemActive())
            std::snprintf(material, sizeof material, "%s", brush_.layer.material.c_str());
        row_label(tr("Material (a .material.json5 of the route)"));
        if (ImGui::InputText("##terrain_material", material, sizeof material)) brush_.layer.material = material;
        auto tiling = brush_.layer.tiling;
        if (float_row(tr("Its textures repeat every"), "##terrain_tiling", tiling, 0.25f, 100.0f, tr("%.1f m"), true)) brush_.layer.tiling = tiling;
        // The layers of the tile under the brush, to take one.
        if (cursor_)
            if (const auto* tile = tiles_.loaded(cursor_->tile_x, cursor_->tile_z); tile && !tile->layers.empty()) {
                ui::wrapped_text(tr("This tile's layers (a click takes one):"));
                for (std::size_t i = 0; i < tile->layers.size(); ++i) {
                    const auto label = tile->layers[i].material + "##terrain_layer" + std::to_string(i);
                    if (ImGui::Selectable(label.c_str(), tile->layers[i].material == brush_.layer.material)) brush_.layer = tile->layers[i];
                }
            }
        ui::wrapped_hint(tr("A tile holds 8 layers at most; Ctrl rubs the layer out."));
        break;
    }
    case BrushKind::holes: ui::wrapped_hint(tr("Cuts holes in the ground (tunnels' mouths); Ctrl fills them.")); break;
    default: break;
    }
    ImGui::Spacing();
    ui::wrapped_checkbox(tr("Keep objects on the ground"), &keep_objects);
    ui::wrapped_hint(tr("Ctrl: the opposite (lower, rub out, fill); Shift: smooth; Esc while held: the stroke dropped; each stroke one "
                        "step of the undo."));
}

void TerrainTools::import_ui() {
    auto& u = *ui_;
    auto& s = u.settings;
    row_label(tr("File (a path, or in the project)"));
    ImGui::InputText("##terrain_import_file", u.file, sizeof u.file);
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
        ImGui::InputText("##terrain_import_mask", u.mask, sizeof u.mask);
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
    last_tool_ = frame_.tool;
    if (chosen) window_open_ = true;
    if (!window_open_) return;
    ui::dockable_next_window();
    ImGui::SetNextWindowSize({380.0f, 620.0f}, ImGuiCond_FirstUseEver);
    if (chosen) ImGui::SetNextWindowFocus();
    const std::string title = std::string(tr("Ground: brushes and heightmaps")) + "###editor_terrain";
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
    brush_settings_ui();
    ImGui::Separator();
    ui::wrapped_text(tile_line().c_str());
    const auto count = unsaved();
    if (count > 0) {
        ui::wrapped_text(trf("%zu tiles changed and not saved (Ctrl+S saves them with the scenes).", count).c_str());
    }
    if (!last_result_.empty()) ui::wrapped_hint(last_result_.c_str());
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
}

} // namespace openrts::editor
