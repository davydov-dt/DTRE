// Relief from geodata (docs/editor.md, stage 7): the Ground window's mode
// "Relief from geodata" (tiles clicked or dragged over in the Edit picture),
// the map window (a point or a box chosen on OpenStreetMap's map), their
// settings, the MCP tool. The data's reading and downloading are dem.cpp's;
// the preview and the step of the undo are the heightmap import's.

#include "terrain_geodata.hpp"

#include <openrts/assets/terrain_tile.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/user_data.hpp>
#include <openrts/formats/msts_geo.hpp>
#include <openrts/formats/terrain.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cfloat>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>

namespace openrts::editor {

namespace fs = std::filesystem;
namespace json5 = core::json5;
using ui::tr;
using ui::trf;

namespace {

constexpr double tile_size = formats::route_tile_size;
constexpr double least_zoom = 2.0, most_zoom = 17.0;
constexpr double megabyte = 1024.0 * 1024.0;

[[nodiscard]] double number_of(const json5::Value* value, const double otherwise) {
    return value && value->is_number() ? value->number : otherwise;
}
[[nodiscard]] bool bool_of(const json5::Value* value, const bool otherwise) {
    return value && value->is_boolean() ? value->boolean : otherwise;
}
[[nodiscard]] std::string string_of(const json5::Value* value, std::string otherwise = {}) {
    return value && value->is_string() ? value->string : std::move(otherwise);
}

[[nodiscard]] TerrainKey tile_of(const double x, const double z) {
    return {static_cast<std::int32_t>(std::floor((x + tile_size * 0.5) / tile_size)), static_cast<std::int32_t>(std::floor((z + tile_size * 0.5) / tile_size))};
}

[[nodiscard]] RouteArea tile_area(const TerrainKey& key) {
    return {key.first * tile_size - tile_size * 0.5, key.second * tile_size - tile_size * 0.5, key.first * tile_size + tile_size * 0.5,
            key.second * tile_size + tile_size * 0.5};
}

// The map tiles' cache: the overlays' (docs/editor.md 3.4), shared.
[[nodiscard]] fs::path map_tile_folder() {
    auto base = core::per_user_directory();
    if (base.empty()) base = core::find_user_data_directory();
    return base / "cache" / "map-tiles";
}

// Files or folders typed, parted by ';' (or lines), quotes taken off.
[[nodiscard]] std::vector<fs::path> split_files(const std::string& text) {
    std::vector<fs::path> out;
    std::string part;
    const auto add = [&] {
        auto begin = part.find_first_not_of(" \t\"'");
        auto end = part.find_last_not_of(" \t\"'");
        if (begin != std::string::npos) out.push_back(core::utf8_path(part.substr(begin, end - begin + 1)));
        part.clear();
    };
    for (const char c : text) {
        if (c == ';' || c == '\n' || c == '\r') add();
        else part += c;
    }
    add();
    return out;
}

// The project's ground: its Terrain sources' tiles and its MSTS tiles.
[[nodiscard]] std::vector<TerrainKey> ground_tiles(const project::Project& project, const fs::path& msts_tiles) {
    std::set<TerrainKey> found;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(project.terrain(), ec)) {
        const auto name = core::path_text(entry.path().filename());
        if (!core::fold_case(name).ends_with(".terrain.json5")) continue;
        // <x>_<z>.terrain.json5
        int x = 0, z = 0;
        const char* end = name.data() + name.size();
        const auto [after_x, ex] = std::from_chars(name.data(), end, x);
        if (ex != std::errc() || after_x == end || *after_x != '_') continue;
        const auto [after_z, ez] = std::from_chars(after_x + 1, end, z);
        if (ez == std::errc() && after_z != after_x + 1) found.insert({x, z});
    }
    if (!msts_tiles.empty())
        for (const auto& entry : fs::directory_iterator(msts_tiles, ec)) {
            const auto name = core::path_text(entry.path().filename());
            const auto low = core::fold_case(name);
            if (!low.ends_with(".t")) continue;
            if (const auto key = formats::terrain_tile_of_name(name.substr(0, name.size() - 2))) found.insert(*key);
        }
    return {found.begin(), found.end()};
}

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

void row_label(const char* label) {
    ui::wrapped_text(label);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

bool double_row(const char* label, const char* id, double& value, const double step, const char* format) {
    row_label(label);
    return ImGui::InputDouble(id, &value, step, step * 10.0, format);
}

// The tile in the middle of a set (nearest their mean).
[[nodiscard]] std::optional<TerrainKey> middle_tile(const std::vector<TerrainKey>& tiles) {
    if (tiles.empty()) return std::nullopt;
    double x = 0.0, z = 0.0;
    for (const auto& [tx, tz] : tiles) x += tx, z += tz;
    x /= static_cast<double>(tiles.size());
    z /= static_cast<double>(tiles.size());
    return *std::min_element(tiles.begin(), tiles.end(), [&](const TerrainKey& a, const TerrainKey& b) {
        return std::hypot(a.first - x, a.second - z) < std::hypot(b.first - x, b.second - z);
    });
}

// The sources' credits written down in the project (Content: the build
// takes the file into the route), each once.
void write_credits(const project::Project& project, const std::vector<std::string>& credits) {
    const auto file = project.content() / "ELEVATION_CREDITS.txt";
    std::string text;
    if (std::ifstream in(file, std::ios::binary); in) text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    bool added = false;
    for (const auto& credit : credits) {
        if (credit.empty() || text.find(credit) != std::string::npos) continue;
        if (text.empty()) text = "Elevation data of this route's ground (written by the openRTS editor):\n";
        text += "\n" + credit + "\n";
        added = true;
    }
    if (added) (void)project::write_file_atomically(file, text);
}

} // namespace

// The request

DemRequest& TerrainTools::geodata_request() {
    return geo_->request;
}

void TerrainTools::set_geodata_fetch(DemFetch fetch) {
    geo_->fetch = fetch;
    geo_->loader = std::make_unique<DemLoader>(std::move(fetch));
}

void TerrainTools::geodata_wait() {
    geo_->loader->wait();
}

bool TerrainTools::geodata_busy() const {
    return geo_->loader->busy();
}

bool TerrainTools::project_without_ground() const {
    if (!frame_.project) return false;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(frame_.project->terrain(), ec))
        if (core::fold_case(core::path_text(entry.path().filename())).ends_with(".terrain.json5")) return false;
    const auto folder = msts_tiles_folder();
    if (!folder.empty())
        for (const auto& entry : fs::directory_iterator(folder, ec))
            if (core::fold_case(core::path_text(entry.path().filename())).ends_with(".t")) return false;
    for (const auto& [x, z] : tiles_.keys())
        if (tiles_.held(x, z).value_or(false)) return false;
    return true;
}

bool TerrainTools::geodata_load(std::vector<TerrainKey> tiles, const std::optional<GeoBox>& box, std::string& error) {
    auto& g = *geo_;
    if (!frame_.world || !frame_.world->active() || !frame_.project) {
        error = tr("The ground is edited on the open project's built route (the Edit tab).");
        return false;
    }
    if (edit_) {
        error = tr("A stroke is under way: finish it first.");
        return false;
    }
    if (import_ && !g.shown) {
        error = tr("A heightmap is shown: apply or cancel it first.");
        return false;
    }
    if (box && tiles.empty()) tiles = tiles_in_box(*box);
    std::sort(tiles.begin(), tiles.end());
    tiles.erase(std::unique(tiles.begin(), tiles.end()), tiles.end());
    if (tiles.empty()) {
        error = tr("Nothing is chosen: click a tile or drag a box.");
        return false;
    }
    if (tiles.size() > dem_most_tiles) {
        error = trf("%zu tiles is too many at once: at most %zu.", tiles.size(), dem_most_tiles);
        return false;
    }
    // A relief shown already: this one in its place.
    if (import_ && g.shown) cancel_heightmap();
    g.shown.reset();
    auto request = g.request;
    request.tiles = tiles;
    request.box = box;
    request.files = split_files(g.files);
    request.cache = g.cache[0] ? core::utf8_path(g.cache) : default_dem_cache();
    g.first_ground = project_without_ground() && unsaved() == 0;
    g.loading_for = attached_;
    g.loading_tiles = tiles;
    g.status.clear();
    g.cache_bytes.reset();
    g.far = false;
    g.reopen = false;
    g.loader->start(std::move(request));
    return true;
}

void TerrainTools::geodata_poll() {
    auto& g = *geo_;
    if (g.marking && (frame_.tool != Tool::terrain || frame_.tab != Tab::edit || mode_ != TerrainMode::geodata)) {
        g.marking = false;
        g.marked.clear();
    }
    // Cancelled elsewhere (Esc, the import's Cancel).
    if (g.shown && !import_) g.shown.reset();
    if (auto result = g.loader->take()) {
        g.cache_bytes.reset();
        if (g.loading_for != attached_) return; // another project meanwhile
        if (!result->ok()) {
            g.status = result->error;
            return;
        }
        std::string error;
        const auto settings = result->settings;
        if (!preview_image(settings, std::move(result->image), true, error)) {
            g.status = trf("Not shown: %s", error.c_str());
            return;
        }
        g.shown = std::move(*result);
        g.shown->image = {};
        g.move_camera = true;
        auto line = trf("Shown: heights %.0f to %.0f m. Apply or Cancel.", g.shown->lowest, g.shown->highest);
        if (!g.shown->none.empty()) line += " " + trf("No data over %zu squares (the sea): 0 m there.", g.shown->none.size());
        if (g.shown->voids > 0) line += " " + trf("%zu points with no data filled from around them.", g.shown->voids);
        g.status = line;
    }
    // The view to the relief shown, when it is far from it.
    if (g.move_camera && import_ && g.shown && frame_.bridge && frame_.bridge->set_camera && frame_.frame && frame_.frame->edit_camera.valid) {
        g.move_camera = false;
        const auto& camera = frame_.frame->edit_camera;
        const glm::mat4 to_scene = glm::inverse(camera.view);
        const glm::dvec3 eye = glm::dvec3(camera.origin.tile_x * tile_size + camera.origin.x, camera.origin.y, camera.origin.tile_z * tile_size + camera.origin.z)
                               + glm::dvec3(glm::vec3(to_scene[3]));
        const auto eye_tile = tile_of(eye.x, eye.z);
        const bool near = std::any_of(g.loading_tiles.begin(), g.loading_tiles.end(), [&](const TerrainKey& key) {
            return std::abs(key.first - eye_tile.first) <= 2 && std::abs(key.second - eye_tile.second) <= 2;
        });
        g.far = false;
        if (const auto middle = middle_tile(g.loading_tiles); middle && !near) {
            const double ground = tiles_.height({middle->first * tile_size, middle->second * tile_size}).value_or(0.0);
            // Refused past the view's reach (the game's numbers round off
            // far from its origin): seen once the route opens there.
            g.far = !frame_.bridge->set_camera(mcp::object_value({{"tile_x", mcp::number_value(middle->first)},
                                                               {"tile_z", mcp::number_value(middle->second)},
                                                               {"x", mcp::number_value(0.0)},
                                                               {"y", mcp::number_value(ground + 700.0)},
                                                               {"z", mcp::number_value(-1800.0)},
                                                               {"yaw", mcp::number_value(0.0)},
                                                               {"pitch", mcp::number_value(20.0)}}))
                         .empty();
        }
    }
}

StrokeResult TerrainTools::geodata_apply() {
    auto& g = *geo_;
    if (!import_ || !g.shown) return {};
    // A project with no ground yet: its route starts at the relief (the
    // route's scene in the same step; project.json5's start_tile).
    std::optional<TerrainKey> start;
    if (g.first_ground) start = middle_tile(g.loading_tiles);
    if (start && frame_.world) {
        auto* world = frame_.world;
        const auto key = *start;
        g.before_commit = [world, key] {
            auto* scene = world->scene(SceneKey::route_scene());
            if (!scene) return;
            for (auto* root : scene->roots())
                if (auto* route = root->get<assets::Route>()) {
                    world->touch(World::key_of(SceneKey::route_scene(), *root));
                    route->has_start = true;
                    route->start_tile_x = key.first;
                    route->start_tile_z = key.second;
                    route->start_x = 0.0;
                    route->start_z = 0.0;
                    world->changed(SceneKey::route_scene());
                    break;
                }
        };
    }
    auto result = finish(std::move(import_), keep_objects, tr("Relief from geodata"));
    g.before_commit = {};
    image_.reset();
    mask_.reset();
    std::string note;
    if (result.changed && start && frame_.set_start_tile) {
        std::string error;
        if (!frame_.set_start_tile(start->first, start->second, error)) note = " " + trf("project.json5 is not written: %s", error.c_str());
    }
    if (result.changed && frame_.project) write_credits(*frame_.project, g.shown->credits);
    g.status = result.changed ? trf("Applied to %zu tiles (one step of the undo).", result.tiles) + note : std::string(tr("Nothing changed."));
    // The first ground, too far for the view: offered to open the route there.
    g.reopen = result.changed && start && g.far && frame_.save_build_open;
    g.shown.reset();
    return result;
}

void TerrainTools::geodata_open_there() {
    auto& g = *geo_;
    if (!frame_.save_build_open) return;
    std::string error;
    if (frame_.save_build_open(error)) {
        g.reopen = false;
        g.status = tr("Saved; the route is built and opens there when ready.");
    } else {
        g.status = trf("Not saved: %s", error.c_str());
    }
}

void TerrainTools::geodata_cancel() {
    auto& g = *geo_;
    const bool was = g.loader->busy() || (import_ && g.shown);
    g.loader->cancel();
    if (import_ && g.shown) cancel_heightmap();
    g.shown.reset();
    g.marking = false;
    g.marked.clear();
    if (was) g.status = tr("Cancelled.");
}

std::string TerrainTools::geodata_status() const {
    const auto& g = *geo_;
    if (g.loader->busy()) {
        const auto p = g.loader->progress();
        if (p.reading) return tr("Reading the heights...");
        if (!p.current.empty())
            return trf("Downloading %s: %.1f MB (%zu of %zu)...", p.current.c_str(), static_cast<double>(p.received) / megabyte, p.cells_done + 1, p.cells);
        return trf("Loading: %zu of %zu...", p.cells_done, p.cells);
    }
    return g.status;
}

// Settings

json5::Value TerrainTools::geodata_settings() const {
    const auto& g = *geo_;
    const auto& r = g.request;
    return mcp::object_value({
        {"source", mcp::string_value(dem_source(r.source).key)},
        {"files", mcp::string_value(g.files)},
        {"cache", mcp::string_value(g.cache)},
        {"offset", mcp::number_value(r.offset)},
        {"multiplier", mcp::number_value(r.multiplier)},
        {"smoothing", mcp::number_value(r.smoothing)},
        {"feather", mcp::number_value(r.feather)},
        {"fill_voids", mcp::boolean_value(r.fill_voids)},
        {"latitude", mcp::number_value(g.latitude)},
        {"longitude", mcp::number_value(g.longitude)},
        {"zoom", mcp::number_value(g.zoom)},
    });
}

void TerrainTools::load_geodata_settings(const json5::Value& v) {
    if (!v.is_object()) return;
    auto& g = *geo_;
    auto& r = g.request;
    if (const auto source = dem_source_of(string_of(v.find("source")))) r.source = *source;
    std::snprintf(g.files, sizeof g.files, "%s", string_of(v.find("files"), g.files).c_str());
    std::snprintf(g.cache, sizeof g.cache, "%s", string_of(v.find("cache"), g.cache).c_str());
    r.offset = std::clamp(number_of(v.find("offset"), r.offset), -10000.0, 10000.0);
    r.multiplier = std::clamp(number_of(v.find("multiplier"), r.multiplier), -100.0, 100.0);
    r.smoothing = static_cast<int>(std::clamp(number_of(v.find("smoothing"), r.smoothing), 0.0, 8.0));
    r.feather = std::clamp(number_of(v.find("feather"), r.feather), 0.0, 5000.0);
    r.fill_voids = bool_of(v.find("fill_voids"), r.fill_voids);
    g.latitude = std::clamp(number_of(v.find("latitude"), g.latitude), -85.0, 85.0);
    g.longitude = std::clamp(number_of(v.find("longitude"), g.longitude), -180.0, 180.0);
    g.zoom = std::clamp(number_of(v.find("zoom"), g.zoom), least_zoom, most_zoom);
}

// The window's parts

void TerrainTools::geodata_actions_ui() {
    auto& g = *geo_;
    const bool busy = g.loader->busy();
    const bool shown = import_ && g.shown;
    ImGui::BeginDisabled(!shown);
    if (ImGui::Button(tr("Apply"))) (void)geodata_apply();
    ImGui::EndDisabled();
    ui::same_line_for(tr("Cancel"));
    ImGui::BeginDisabled(!busy && !shown);
    if (ImGui::Button(tr("Cancel"))) geodata_cancel();
    ImGui::EndDisabled();
    if (busy) {
        const auto p = g.loader->progress();
        const float part = p.reading ? 1.0f : p.cells > 0 ? static_cast<float>(p.cells_done) / static_cast<float>(p.cells) : 0.0f;
        ImGui::ProgressBar(part, {-FLT_MIN, 0.0f}, "");
    }
    if (const auto status = geodata_status(); !status.empty()) ui::wrapped_text(status.c_str());
    if (shown) ui::wrapped_text(import_cost().c_str());
    if (shown && g.far) ui::wrapped_text(tr("It is too far from the view to be shown here."));
    if (g.reopen && !shown && !busy) {
        ui::wrapped_text(tr("The new ground is too far from the view to be shown here."));
        if (ui::wrapped_button(tr("Save, build and open the route there"))) geodata_open_there();
    }
}

void TerrainTools::geodata_show_place() {
    auto& g = *geo_;
    std::string error;
    const auto point = parse_coordinates(g.place, error);
    if (!point) {
        g.place_error = error;
        return;
    }
    const auto key = tile_at(point->latitude, point->longitude);
    if (!key) {
        g.place_error = tr("The place is off MSTS's map of the world.");
        return;
    }
    g.place_error.clear();
    g.map_open = true;
    g.map_placed = true;
    g.latitude = std::clamp(point->latitude, -85.0, 85.0);
    g.longitude = point->longitude;
    g.zoom = 12.0;
    g.chosen = {*key};
    g.box.reset();
    g.clip = false;
    g.map_note.clear();
}

void TerrainTools::geodata_advanced_ui() {
    auto& g = *geo_;
    auto& r = g.request;
    ui::wrapped_text(tr("Elevation data:"));
    for (const auto& source : dem_sources())
        if (ImGui::RadioButton(tr(source.name), r.source == source.kind)) r.source = source.kind;
    if (r.source == DemSourceKind::files) {
        row_label(tr("Files or folders (.hgt, .hgt.gz, .tif; several parted by ;)"));
        ImGui::InputText("##geo_files", g.files, sizeof g.files);
    }
    row_label(tr("A place by latitude and longitude (53.76, 87.13)"));
    if (ImGui::InputText("##geo_place", g.place, sizeof g.place, ImGuiInputTextFlags_EnterReturnsTrue)) geodata_show_place();
    if (ui::wrapped_button(tr("Show it on the map and choose its tile"))) geodata_show_place();
    if (!g.place_error.empty()) ui::wrapped_text(g.place_error.c_str());
    if (g.box) ui::wrapped_checkbox(tr("Only inside the box (the ground round it kept)"), &g.clip);
    double_row(tr("Heights plus, m"), "##geo_offset", r.offset, 1.0, "%.1f");
    double_row(tr("Heights times"), "##geo_multiplier", r.multiplier, 0.1, "%.3f");
    row_label(tr("Smoothing passes (0: none)"));
    ImGui::SliderInt("##geo_smoothing", &r.smoothing, 0, 8);
    double_row(tr("Fading into the ground beside it over, m"), "##geo_feather", r.feather, 10.0, "%.0f");
    r.feather = std::clamp(r.feather, 0.0, 5000.0);
    ui::wrapped_checkbox(tr("Fill gaps in the data from around them"), &r.fill_voids);
    row_label(tr("Cache folder (empty: the usual one)"));
    ImGui::InputText("##geo_cache", g.cache, sizeof g.cache);
    const auto folder = g.cache[0] ? core::utf8_path(g.cache) : default_dem_cache();
    if (!g.cache_bytes && !g.loader->busy()) g.cache_bytes = dem_cache_bytes(folder);
    ImGui::BeginDisabled(g.loader->busy());
    if (ui::wrapped_button(trf("Empty the cache (%.0f MB)", static_cast<double>(g.cache_bytes.value_or(0)) / megabyte).c_str())) {
        std::string error;
        g.status = clear_dem_cache(folder, error) ? std::string(tr("The cache is emptied.")) : error;
        g.cache_bytes.reset();
    }
    ImGui::EndDisabled();
}

void TerrainTools::geodata_ui() {
    ui::wrapped_text(tr("Click a tile in the picture, or drag over several: their relief comes from elevation data."));
    geodata_actions_ui();
    ui::wrapped_hint(trf("Heights: %s. Their credits go into Content/ELEVATION_CREDITS.txt.", tr(dem_source(geo_->request.source).name)).c_str());
    if (ImGui::CollapsingHeader(tr("More settings"))) geodata_advanced_ui();
}

// The picture

void TerrainTools::geodata_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered) {
    auto& g = *geo_;
    g.hovered.reset();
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
    const bool pointing = (hovered || g.marking) && inside && !io.KeyAlt;
    // The tile under the cursor: of the ground there, else where its ray
    // meets the plane of the new ground's height (no ground there yet).
    if (pointing && frame_.bridge && frame_.bridge->ground_under)
        if (const auto ground = frame_.bridge->ground_under(mx, my))
            g.hovered = tile_of(ground->place.tile_x * tile_size + ground->place.x, ground->place.tile_z * tile_size + ground->place.z);
    if (pointing && !g.hovered) {
        const float t = std::tan(camera.fov * 0.5f);
        const glm::vec3 seen{(mx * 2.0f - 1.0f) * t * camera.aspect, (1.0f - my * 2.0f) * t, -1.0f};
        const glm::dvec3 direction = glm::normalize(glm::dvec3(glm::vec3(to_scene * glm::vec4(seen, 0.0f))));
        if (std::abs(direction.y) > 1e-6) {
            const double s = (new_tile_height - eye.y) / direction.y;
            if (s > 0.0) {
                const auto at = eye + direction * s;
                const auto key = tile_of(at.x, at.z);
                if (std::abs(key.first - eye_tile.first) <= 6 && std::abs(key.second - eye_tile.second) <= 6) g.hovered = key;
            }
        }
    }
    const bool busy = g.loader->busy();
    const bool blocked = busy || (import_ && !g.shown) || edit_;
    // A press starts the marking, a drag adds tiles, the release loads them.
    if (!g.marking) {
        if (hovered && g.hovered && !io.KeyAlt && !blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            g.marking = true;
            g.marked = {*g.hovered};
        }
    } else {
        has_mouse_ = true;
        if (g.hovered && std::find(g.marked.begin(), g.marked.end(), *g.hovered) == g.marked.end() && g.marked.size() < dem_most_tiles)
            g.marked.push_back(*g.hovered);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            auto keys = std::exchange(g.marked, {});
            g.marking = false;
            std::string error;
            if (!geodata_load(std::move(keys), std::nullopt, error)) g.status = error;
        }
    }
    // The tiles outlined on the ground (or on the new ground's plane).
    const auto outline = [&](const TerrainKey& key, const ImU32 colour, const float thickness) {
        const auto area = tile_area(key);
        const auto edge = [&](const double x0, const double z0, const double x1, const double z1) {
            constexpr int parts = 16;
            std::optional<ImVec2> last;
            for (int i = 0; i <= parts; ++i) {
                const double f = static_cast<double>(i) / parts;
                const RoutePoint at{x0 + (x1 - x0) * f, z0 + (z1 - z0) * f};
                double y = new_tile_height;
                if (frame_.bridge && frame_.bridge->ground_at)
                    if (const auto hit = frame_.bridge->ground_at(route_position(at))) y = hit->place.y + 0.5;
                const auto p = on_screen(at.x, y, at.z, pos, size);
                if (p && last) list->AddLine(*last, *p, colour, thickness);
                last = p;
            }
        };
        const double in = 1.0;
        edge(area.west + in, area.south + in, area.east - in, area.south + in);
        edge(area.east - in, area.south + in, area.east - in, area.north - in);
        edge(area.east - in, area.north - in, area.west + in, area.north - in);
        edge(area.west + in, area.north - in, area.west + in, area.south + in);
    };
    if (busy)
        for (const auto& key : g.loading_tiles) outline(key, IM_COL32(255, 170, 60, 230), 2.0f);
    for (const auto& key : g.marked) outline(key, IM_COL32(90, 230, 110, 240), 3.0f);
    if (g.hovered && !g.marking) outline(*g.hovered, IM_COL32(255, 255, 255, 220), 2.0f);
    std::string label;
    if (busy) label = tr("Loading the relief...");
    else if (import_ && !g.shown) label = tr("A heightmap is shown: apply or cancel it first.");
    else if (g.marking) label = trf("Marked: %zu tiles. Let go of the button to load their relief (Esc: none).", g.marked.size());
    else if (g.hovered) label = trf("Tile %d, %d: a click loads its relief from elevation data.", g.hovered->first, g.hovered->second);
    if (hovered && inside) picture_label(list, io.MousePos, label, pos, size);
}

// The map window

void TerrainTools::open_geodata_map() {
    geo_->map_open = true;
}

void TerrainTools::geodata_choose_box(const GeoBox& box) {
    auto& g = *geo_;
    g.box = box;
    g.chosen.clear();
    g.map_note.clear();
    // Its size first: tiles_in_box over a huge box would take long.
    const double middle = (box.north + box.south) * 0.5;
    const double north_south = (box.north - box.south) * 111320.0;
    const double east_west = (box.east - box.west) * 111320.0 * (std::max)(std::cos(middle * 3.14159265358979323846 / 180.0), 0.05);
    const double about = (std::ceil(north_south / tile_size) + 1.0) * (std::ceil(east_west / tile_size) + 1.0);
    if (about > 4.0 * dem_most_tiles) {
        g.map_note = trf("The box is too big: at most %zu tiles at once (about 16 by 16 km).", dem_most_tiles);
        return;
    }
    g.chosen = tiles_in_box(box);
    if (g.chosen.size() > dem_most_tiles) g.map_note = trf("%zu tiles is too many at once: at most %zu.", g.chosen.size(), dem_most_tiles);
}

void TerrainTools::draw_geodata_map() {
    auto& g = *geo_;
    if (!g.map_open) return;
    // The project's ground: read once a project, the map placed over it
    // (and its tiles chosen when they are few enough).
    // Read again when the ground changed (a step, a save).
    const auto seen = attached_ + "|" + std::to_string(frame_.world ? frame_.world->revision() : 0) + "|" + std::to_string(unsaved());
    if (g.project_tiles_of != seen) {
        g.project_tiles_of = seen;
        g.project_tiles = frame_.project ? ground_tiles(*frame_.project, msts_tiles_folder()) : std::vector<TerrainKey>{};
        for (const auto& [x, z] : tiles_.keys())
            if (tiles_.held(x, z).value_or(false) && std::find(g.project_tiles.begin(), g.project_tiles.end(), TerrainKey{x, z}) == g.project_tiles.end())
                g.project_tiles.emplace_back(x, z);
        g.project_corners.clear();
        for (const auto& [tx, tz] : g.project_tiles) {
            std::array<formats::GeoPoint, 4> corners{};
            constexpr double h = tile_size * 0.5;
            const std::pair<double, double> at[4] = {{-h, -h}, {h, -h}, {h, h}, {-h, h}};
            bool ok = true;
            for (int i = 0; i < 4 && ok; ++i) {
                const auto p = formats::msts_geo_point(tx, tz, at[i].first, at[i].second);
                ok = p.has_value();
                if (p) corners[static_cast<std::size_t>(i)] = *p;
            }
            if (ok) g.project_corners.push_back(corners);
        }
        if (!g.project_tiles.empty() && !g.map_placed) {
            g.map_placed = true;
            if (const auto box = box_of_tiles(g.project_tiles)) {
                g.latitude = (box->north + box->south) * 0.5;
                g.longitude = (box->west + box->east) * 0.5;
                const auto a = mercator_pixel(box->north, box->west, 0), b = mercator_pixel(box->south, box->east, 0);
                const double wide = (std::max)(std::abs(b[0] - a[0]), 1e-9), high = (std::max)(std::abs(b[1] - a[1]), 1e-9);
                g.zoom = std::clamp(std::log2((std::min)(560.0 / wide, 360.0 / high)), least_zoom, 15.0);
                if (g.project_tiles.size() <= dem_most_tiles) {
                    g.box = *box;
                    g.chosen = g.project_tiles;
                    g.clip = false;
                }
            }
        }
    }
    ui::dockable_next_window();
    ImGui::SetNextWindowSize({760.0f, 680.0f}, ImGuiCond_FirstUseEver);
    const std::string title = std::string(tr("Relief from a map")) + "###editor_geodata_map";
    if (!ImGui::Begin(title.c_str(), &g.map_open)) {
        ImGui::End();
        return;
    }
    if (!frame_.world || !frame_.world->active()) {
        ui::wrapped_hint(tr("The ground is edited on the open project's built route (the Edit tab)."));
        ImGui::End();
        return;
    }
    const bool busy = g.loader->busy();
    if (g.chosen.empty()) ui::wrapped_text(tr("Click a tile on the map, or drag a box over several."));
    else ui::wrapped_text(trf("Chosen: %zu tiles (at most %zu at once).", g.chosen.size(), dem_most_tiles).c_str());
    if (!g.map_note.empty()) ui::wrapped_text(g.map_note.c_str());
    ImGui::BeginDisabled(busy || g.chosen.empty() || g.chosen.size() > dem_most_tiles);
    if (ImGui::Button(tr("Load the relief"))) {
        std::string error;
        if (!geodata_load(g.chosen, g.clip ? g.box : std::nullopt, error)) g.status = error;
    }
    ImGui::EndDisabled();
    ui::same_line_for(tr("Apply"));
    geodata_actions_ui();
    ui::wrapped_hint(trf("Heights: %s. Their credits go into Content/ELEVATION_CREDITS.txt.", tr(dem_source(g.request.source).name)).c_str());
    if (ImGui::CollapsingHeader(tr("More settings"))) geodata_advanced_ui();
    ui::wrapped_hint(tr("Click: a tile. Drag: a box. Ctrl+click: one more tile. Right button: move the map. Wheel: zoom."));

    // The map: OpenStreetMap's tiles in Web Mercator at a zoom between two whole ones.
    ImVec2 size = ImGui::GetContentRegionAvail();
    size.x = (std::max)(size.x, 120.0f);
    size.y = (std::max)(size.y, 260.0f);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1{p0.x + size.x, p0.y + size.y};
    ImGui::InvisibleButton("##geo_map", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    auto* list = ImGui::GetWindowDrawList();
    const auto& io = ImGui::GetIO();
    const ImVec2 mid{p0.x + size.x * 0.5f, p0.y + size.y * 0.5f};
    const auto view = [&](const double zoom) {
        const int z = static_cast<int>(std::clamp(std::floor(zoom), 0.0, most_zoom));
        return std::pair{z, std::pow(2.0, zoom - z)};
    };
    // Moved (the right button) and zoomed (the wheel, round the cursor).
    {
        const auto [z, scale] = view(g.zoom);
        if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0.0f)) {
            const auto c = mercator_pixel(g.latitude, g.longitude, z);
            const auto centre = mercator_geo(c[0] - io.MouseDelta.x / scale, c[1] - io.MouseDelta.y / scale, z);
            g.latitude = std::clamp(centre.latitude, -85.0, 85.0);
            g.longitude = std::remainder(centre.longitude, 360.0);
        }
        if (hovered && io.MouseWheel != 0.0f) {
            const auto c = mercator_pixel(g.latitude, g.longitude, z);
            const auto under = mercator_geo(c[0] + (io.MousePos.x - mid.x) / scale, c[1] + (io.MousePos.y - mid.y) / scale, z);
            g.zoom = std::clamp(g.zoom + io.MouseWheel * 0.5, least_zoom, most_zoom);
            const auto [nz, nscale] = view(g.zoom);
            const auto p = mercator_pixel(under.latitude, under.longitude, nz);
            const auto centre = mercator_geo(p[0] - (io.MousePos.x - mid.x) / nscale, p[1] - (io.MousePos.y - mid.y) / nscale, nz);
            g.latitude = std::clamp(centre.latitude, -85.0, 85.0);
            g.longitude = std::remainder(centre.longitude, 360.0);
        }
    }
    const auto [z, scale] = view(g.zoom);
    const auto c = mercator_pixel(g.latitude, g.longitude, z);
    const double world = 256.0 * std::pow(2.0, z);
    const auto to_screen = [&](const double latitude, const double longitude) {
        const auto p = mercator_pixel(std::clamp(latitude, -85.05, 85.05), longitude, z);
        double dx = p[0] - c[0];
        if (dx > world * 0.5) dx -= world;
        if (dx < -world * 0.5) dx += world;
        return ImVec2{static_cast<float>(mid.x + dx * scale), static_cast<float>(mid.y + (p[1] - c[1]) * scale)};
    };
    const auto to_geo = [&](const ImVec2 s) {
        auto geo = mercator_geo(c[0] + (s.x - mid.x) / scale, c[1] + (s.y - mid.y) / scale, z);
        geo.longitude = std::remainder(geo.longitude, 360.0);
        return geo;
    };
    list->PushClipRect(p0, p1, true);
    list->AddRectFilled(p0, p1, IM_COL32(38, 42, 50, 255));
    if (!g.map_tiles) g.map_tiles = std::make_unique<TileCache>(map_tile_folder());
    {
        const int n = 1 << z;
        const double half_w = size.x * 0.5 / scale, half_h = size.y * 0.5 / scale;
        const int x0 = static_cast<int>(std::floor((c[0] - half_w) / 256.0)), x1 = static_cast<int>(std::floor((c[0] + half_w) / 256.0));
        const int y0 = (std::max)(0, static_cast<int>(std::floor((c[1] - half_h) / 256.0)));
        const int y1 = (std::min)(n - 1, static_cast<int>(std::floor((c[1] + half_h) / 256.0)));
        std::vector<TileKey> want;
        int uploads = 0;
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1 && x - x0 < 64; ++x) {
                const TileKey key{z, ((x % n) + n) % n, y};
                if (std::find(want.begin(), want.end(), key) == want.end()) want.push_back(key);
                const ImVec2 a{static_cast<float>(mid.x + (x * 256.0 - c[0]) * scale), static_cast<float>(mid.y + (y * 256.0 - c[1]) * scale)};
                const ImVec2 b{static_cast<float>(a.x + 256.0 * scale), static_cast<float>(a.y + 256.0 * scale)};
                // The tile, else a coarser one's part over it while it comes.
                for (int up = 0; up <= 4 && up <= z; ++up) {
                    const TileKey shown{z - up, key.x >> up, key.y >> up};
                    const auto image = g.map_tiles->peek(osm_tile_url, shown);
                    if (!image || !frame_.bridge || !frame_.bridge->picture) continue;
                    const auto name = "osm/" + std::to_string(shown.z) + "/" + std::to_string(shown.x) + "/" + std::to_string(shown.y);
                    static const std::vector<std::uint8_t> none;
                    auto texture = frame_.bridge->picture(name, image->width, image->height, none);
                    if (!texture && uploads < 8) {
                        texture = frame_.bridge->picture(name, image->width, image->height, image->pixels);
                        ++uploads;
                    }
                    if (!texture) continue;
                    const float part = 1.0f / static_cast<float>(1 << up);
                    const ImVec2 uv0{static_cast<float>(key.x & ((1 << up) - 1)) * part, static_cast<float>(key.y & ((1 << up) - 1)) * part};
                    list->AddImage(texture, a, b, uv0, {uv0.x + part, uv0.y + part});
                    break;
                }
            }
        if (want != g.wanted) {
            g.map_tiles->want(osm_tile_url, want);
            g.wanted = std::move(want);
        }
    }
    // The tiles: the project's ground (blue), the chosen (green), the
    // loading (orange); the box (yellow).
    const auto polygon = [&](const std::array<formats::GeoPoint, 4>& corners, const ImU32 colour, const float thickness, const ImU32 fill) {
        ImVec2 points[4];
        for (std::size_t i = 0; i < 4; ++i) points[i] = to_screen(corners[i].latitude, corners[i].longitude);
        if (fill) list->AddConvexPolyFilled(points, 4, fill);
        list->AddPolyline(points, 4, colour, ImDrawFlags_Closed, thickness);
    };
    const auto corners_of = [](const TerrainKey& key) -> std::optional<std::array<formats::GeoPoint, 4>> {
        constexpr double h = tile_size * 0.5;
        const std::pair<double, double> at[4] = {{-h, -h}, {h, -h}, {h, h}, {-h, h}};
        std::array<formats::GeoPoint, 4> out{};
        for (std::size_t i = 0; i < 4; ++i) {
            const auto p = formats::msts_geo_point(key.first, key.second, at[i].first, at[i].second);
            if (!p) return std::nullopt;
            out[i] = *p;
        }
        return out;
    };
    for (const auto& corners : g.project_corners) polygon(corners, IM_COL32(80, 160, 255, 220), 1.5f, IM_COL32(80, 160, 255, 40));
    for (const auto& key : g.chosen)
        if (const auto corners = corners_of(key)) polygon(*corners, IM_COL32(60, 220, 90, 255), 2.0f, IM_COL32(60, 220, 90, 70));
    if (busy)
        for (const auto& key : g.loading_tiles)
            if (const auto corners = corners_of(key)) polygon(*corners, IM_COL32(255, 170, 60, 255), 2.5f, 0);
    if (g.box) {
        const auto a = to_screen(g.box->north, g.box->west), b = to_screen(g.box->south, g.box->east);
        list->AddRect(a, b, IM_COL32(255, 220, 60, 255), 0.0f, 0, 2.0f);
    }
    // The press: a click chooses the tile under it, a drag a box.
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const auto geo = to_geo(io.MousePos);
        g.drag_from = std::array{geo.latitude, geo.longitude};
        g.dragging = false;
    }
    if (g.drag_from) {
        const auto drag = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f);
        if (std::hypot(drag.x, drag.y) > 5.0f) g.dragging = true;
        const auto here = to_geo(io.MousePos);
        const GeoBox box{(std::max)((*g.drag_from)[0], here.latitude), (std::min)((*g.drag_from)[0], here.latitude),
                         (std::min)((*g.drag_from)[1], here.longitude), (std::max)((*g.drag_from)[1], here.longitude)};
        if (g.dragging) list->AddRect(to_screen(box.north, box.west), to_screen(box.south, box.east), IM_COL32(255, 255, 255, 230), 0.0f, 0, 1.5f);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (g.dragging) {
                geodata_choose_box(box);
            } else if (const auto key = tile_at(here.latitude, here.longitude)) {
                const auto it = std::find(g.chosen.begin(), g.chosen.end(), *key);
                if (io.KeyCtrl) {
                    if (it != g.chosen.end()) g.chosen.erase(it);
                    else g.chosen.push_back(*key);
                } else {
                    g.chosen = {*key};
                }
                g.box.reset();
                g.clip = false;
                g.map_note = g.chosen.size() > dem_most_tiles ? trf("%zu tiles is too many at once: at most %zu.", g.chosen.size(), dem_most_tiles) : std::string();
            }
            g.drag_from.reset();
            g.dragging = false;
        }
    }
    // The tile under the cursor, and where it is.
    if (hovered && !g.dragging) {
        const auto geo = to_geo(io.MousePos);
        if (const auto key = tile_at(geo.latitude, geo.longitude)) {
            if (g.zoom >= 8.0)
                if (const auto corners = corners_of(*key)) polygon(*corners, IM_COL32(255, 255, 255, 200), 1.5f, 0);
            picture_label(list, io.MousePos, trf("%.5f, %.5f: tile %d, %d", geo.latitude, geo.longitude, key->first, key->second), p0, size);
        }
    }
    // OpenStreetMap's tiles are never shown without its credit.
    {
        const char* credit = osm_attribution;
        const ImVec2 text = ImGui::CalcTextSize(credit);
        const ImVec2 a{p1.x - text.x - 8.0f, p1.y - text.y - 4.0f};
        list->AddRectFilled({a.x - 4.0f, a.y - 2.0f}, {p1.x, p1.y}, IM_COL32(255, 255, 255, 200));
        list->AddText(a, IM_COL32(20, 20, 20, 255), credit);
    }
    list->PopClipRect();
    ImGui::End();
}

// MCP

void TerrainTools::add_geodata_tool(mcp::Endpoint& endpoint) {
    using mcp::enum_schema;
    using mcp::object_schema;
    using mcp::typed_schema;
    endpoint.add_tool({
        .name = "terrain_geodata",
        .title = "Relief from elevation data",
        .description = "Real relief for the ground (docs/editor.md, stage 7), as the Ground window's \"Relief from geodata\" and its map "
                       "window do. action load: the elevation data of tiles ([[tile_x, tile_z], ...]), of a box {north, south, west, east} "
                       "(degrees; clip: only inside it), or of the tile at point (\"53.76, 87.13\"), downloaded (Terrain Tiles, "
                       "Copernicus GLO-30: no key) or read from files, on a thread of its own: it returns at once; status: what it is "
                       "doing, then the preview shown (heights, tiles made and changed); apply: one step of the undo; cancel; "
                       "map: the map window opened (at point, its tile chosen); open_there: after the first ground of a project "
                       "applied too far from the view, the project saved, built and its route opened there (the editor starts again). "
                       "source, files, offset, multiplier, smoothing, feather, fill_voids, cache: kept as the window's settings.",
        .input_schema = object_schema({{"action", enum_schema({"load", "status", "apply", "cancel", "map", "open_there"}, "What to do.")},
                                       {"tiles", typed_schema("array", "Tiles, each [tile_x, tile_z].")},
                                       {"box", typed_schema("object", "{north, south, west, east}, degrees: its tiles.")},
                                       {"clip", typed_schema("boolean", "With box: only inside it (the ground round it kept).")},
                                       {"point", typed_schema("string", "A place, \"53.76, 87.13\" as a web map gives it: its tile.")},
                                       {"source", enum_schema({"terrain_tiles", "copernicus", "files"}, "Where the heights come from.")},
                                       {"files", typed_schema("array", "source files: .hgt, .hgt.gz, .tif files or folders.")},
                                       {"offset", typed_schema("number", "Metres added.")},
                                       {"multiplier", typed_schema("number", "Heights times.")},
                                       {"smoothing", typed_schema("integer", "Smoothing passes, 0..8.")},
                                       {"feather", typed_schema("number", "Metres it fades into the ground beside it.")},
                                       {"fill_voids", typed_schema("boolean", "Gaps in the data filled from around them.")},
                                       {"cache", typed_schema("string", "The cache folder (\"\": the usual one).")}},
                                      {"action"}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                auto& g = *geo_;
                const auto action = string_of(args.find("action"));
                if (action == "cancel") {
                    geodata_cancel();
                    return reply(mcp::text_result("cancelled"));
                }
                if (action == "open_there") {
                    if (!g.reopen) return reply(mcp::text_result("nothing to open: only after the first ground applied too far from the view", true));
                    geodata_open_there();
                    return reply(mcp::text_result(g.status));
                }
                if (action == "map") {
                    g.map_open = true;
                    if (const auto* p = args.find("point"); p && p->is_string()) {
                        std::snprintf(g.place, sizeof g.place, "%s", p->string.c_str());
                        geodata_show_place();
                        if (!g.place_error.empty()) return reply(mcp::text_result(g.place_error, true));
                    }
                    return reply(mcp::text_result("the map window is open"));
                }
                if (action == "status") {
                    auto out = mcp::object_value({{"busy", mcp::boolean_value(g.loader->busy())},
                                                  {"status", mcp::string_value(geodata_status())},
                                                  {"shown", mcp::boolean_value(import_ && g.shown)},
                                                  {"too_far_to_show", mcp::boolean_value(g.far)},
                                                  {"open_there_offered", mcp::boolean_value(g.reopen)}});
                    if (g.loader->busy()) {
                        const auto p = g.loader->progress();
                        mcp::set_member(out, "done", mcp::number_value(static_cast<double>(p.cells_done)));
                        mcp::set_member(out, "of", mcp::number_value(static_cast<double>(p.cells)));
                        mcp::set_member(out, "received_mb", mcp::number_value(std::round(static_cast<double>(p.received) / megabyte * 10.0) / 10.0));
                    }
                    if (import_ && g.shown) {
                        const auto& r = *g.shown;
                        std::vector<json5::Value> none;
                        for (const auto& name : r.none) none.push_back(mcp::string_value(name));
                        const auto count = import_->import_count();
                        mcp::set_member(out, "lowest", mcp::number_value(r.lowest));
                        mcp::set_member(out, "highest", mcp::number_value(r.highest));
                        mcp::set_member(out, "downloaded", mcp::number_value(static_cast<double>(r.downloaded)));
                        mcp::set_member(out, "cached", mcp::number_value(static_cast<double>(r.cached)));
                        mcp::set_member(out, "voids", mcp::number_value(static_cast<double>(r.voids)));
                        mcp::set_member(out, "no_data", mcp::array_value(std::move(none)));
                        mcp::set_member(out, "tiles_made", mcp::number_value(static_cast<double>(count.made)));
                        mcp::set_member(out, "tiles_changed", mcp::number_value(static_cast<double>(count.changed)));
                    }
                    return reply(mcp::text_result(json5::write(out, {.strict = true})));
                }
                if (!frame_.world || !frame_.world->active()) return reply(mcp::text_result("the live world is off", true));
                if (action == "apply") {
                    if (!import_ || !g.shown) return reply(mcp::text_result("no relief shown: load first, then wait for status shown", true));
                    frame_.world->set_step_prefix("MCP: ");
                    const auto result = geodata_apply();
                    frame_.world->set_step_prefix({});
                    return reply(mcp::text_result(json5::write(mcp::object_value({{"changed", mcp::boolean_value(result.changed)},
                                                                                  {"tiles", mcp::number_value(static_cast<double>(result.tiles))},
                                                                                  {"status", mcp::string_value(g.status)},
                                                                                  {"undo_next", mcp::string_value(frame_.world->undo().undo_name())}}),
                                                               {.strict = true})));
                }
                if (action != "load") return reply(mcp::text_result("action: load, status, apply, cancel or map", true));
                auto& r = g.request;
                if (const auto* s = args.find("source"); s && s->is_string()) {
                    const auto source = dem_source_of(s->string);
                    if (!source) return reply(mcp::text_result("source: terrain_tiles, copernicus or files", true));
                    r.source = *source;
                }
                if (const auto* f = args.find("files"); f && f->is_array()) {
                    std::string text;
                    for (const auto& item : f->items)
                        if (item.is_string()) text += (text.empty() ? "" : ";") + item.string;
                    std::snprintf(g.files, sizeof g.files, "%s", text.c_str());
                }
                if (const auto* f = args.find("cache"); f && f->is_string()) std::snprintf(g.cache, sizeof g.cache, "%s", f->string.c_str());
                r.offset = number_of(args.find("offset"), r.offset);
                r.multiplier = number_of(args.find("multiplier"), r.multiplier);
                r.smoothing = static_cast<int>(std::clamp(number_of(args.find("smoothing"), r.smoothing), 0.0, 8.0));
                r.feather = std::clamp(number_of(args.find("feather"), r.feather), 0.0, 5000.0);
                r.fill_voids = bool_of(args.find("fill_voids"), r.fill_voids);
                std::vector<TerrainKey> tiles;
                if (const auto* t = args.find("tiles"); t && t->is_array())
                    for (const auto& item : t->items)
                        if (item.is_array() && item.items.size() == 2 && item.items[0].is_number() && item.items[1].is_number())
                            tiles.emplace_back(static_cast<std::int32_t>(item.items[0].number), static_cast<std::int32_t>(item.items[1].number));
                std::optional<GeoBox> box;
                if (const auto* b = args.find("box"); b && b->is_object())
                    box = GeoBox{number_of(b->find("north"), 0), number_of(b->find("south"), 0), number_of(b->find("west"), 0), number_of(b->find("east"), 0)};
                if (const auto* p = args.find("point"); p && p->is_string()) {
                    std::string error;
                    const auto point = parse_coordinates(p->string, error);
                    if (!point) return reply(mcp::text_result(error, true));
                    const auto key = tile_at(point->latitude, point->longitude);
                    if (!key) return reply(mcp::text_result("the place is off MSTS's map", true));
                    tiles.push_back(*key);
                }
                if (box && tiles.empty()) {
                    geodata_choose_box(*box);
                    if (!g.map_note.empty()) return reply(mcp::text_result(g.map_note, true));
                    tiles = g.chosen;
                }
                const bool clip = bool_of(args.find("clip"), false);
                std::string error;
                if (!geodata_load(tiles, clip ? box : std::nullopt, error)) return reply(mcp::text_result(error, true));
                std::vector<json5::Value> list;
                for (const auto& [x, z] : g.loading_tiles) list.push_back(mcp::array_value({mcp::number_value(x), mcp::number_value(z)}));
                reply(mcp::text_result(json5::write(mcp::object_value({{"loading", mcp::boolean_value(true)}, {"tiles", mcp::array_value(std::move(list))}}),
                                                    {.strict = true})));
            },
    });
}

} // namespace openrts::editor
