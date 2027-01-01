// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "overlay_tools.hpp"

#include "field_ui.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/user_data.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>

namespace openrts::editor {

namespace fs = std::filesystem;
namespace json5 = core::json5;
using ui::tr;
using ui::trf;

namespace {

constexpr double tile_size = 2048.0;

[[nodiscard]] bool boxes_meet(const GeoBox& a, const GeoBox& b) {
    return a.west <= b.east && b.west <= a.east && a.south <= b.north && b.south <= a.north;
}

[[nodiscard]] fs::path default_cache_folder() {
    auto base = core::per_user_directory();
    if (base.empty()) base = core::find_user_data_directory();
    return base / "cache" / "map-tiles";
}

[[nodiscard]] std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

// A label on its own line (wrapped at the window's edge), the field under
// it as wide as the window.
void label_line(const char* label) {
    ui::wrapped_text(label);
    ImGui::SetNextItemWidth(-1.0f);
}

[[nodiscard]] bool input_text(const char* label, const char* id, std::string& text) {
    label_line(label);
    char buffer[1024];
    std::snprintf(buffer, sizeof(buffer), "%s", text.c_str());
    if (!ImGui::InputText(id, buffer, sizeof(buffer))) return false;
    text = buffer;
    return true;
}

[[nodiscard]] std::optional<std::string> read_file(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

[[nodiscard]] bool same_file(const fs::path& file, const std::string& bytes) {
    std::error_code ec;
    if (fs::file_size(file, ec) != bytes.size() || ec) return false;
    const auto there = read_file(file);
    return there && *there == bytes;
}

bool write_file(const fs::path& file, const std::string& bytes, std::string& error) {
    if (project::write_file_atomically(file, bytes)) return true;
    error = "cannot write " + utf8(file);
    return false;
}

[[nodiscard]] json5::Value overlay_json(const Overlay& o) {
    auto parsed = json5::parse(write_overlay(o));
    return parsed.ok() ? std::move(*parsed.value) : json5::Value{};
}

} // namespace

struct OverlayTools::AddUi {
    std::string name = "map";
    int kind = 1; // 0 an image, 1 tiles
    std::string image;
    int tie = 0;  // 0 corners, 1 pins
    double north = 0.0, south = 0.0, west = 0.0, east = 0.0;
    int projection = 0;
    int pin_count = 2;
    std::array<OverlayPin, 3> pins{};
    std::array<int, 3> pin_tile_x{}, pin_tile_z{};
    std::array<double, 3> pin_x{}, pin_z{};
    std::string url = osm_tile_url;
    int max_zoom = 19;
    std::string attribution = osm_attribution;
    float opacity = 0.6f;
    std::string result;
};

OverlayTools::OverlayTools(fs::path cache_folder, TileCache::Fetch fetch, const bool threaded)
    : cache_(std::make_unique<TileCache>(cache_folder.empty() ? default_cache_folder() : std::move(cache_folder), std::move(fetch), TileCache::Clock{},
                                         threaded)),
      threaded_(threaded), add_(std::make_unique<AddUi>()), marks_(threaded) {
    if (threaded_) worker_ = std::thread([this] { work(); });
}

OverlayTools::~OverlayTools() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
}

fs::path OverlayTools::image_path(const std::string& image) const {
    const auto path = core::utf8_path(image);
    return path.is_absolute() ? path : root_ / path;
}

void OverlayTools::read(const bool pictures) {
    read_errors_.clear();
    overlays_ = folder_.empty() ? std::vector<Overlay>{} : read_overlays(folder_, read_errors_);
    kept_ = overlays_;
    if (pictures) publish();
    tell_marks();
}

void OverlayTools::tell_marks() {
    std::vector<std::pair<Overlay, fs::path>> layers;
    for (const auto& o : overlays_)
        if (o.kind == OverlayKind::marks) layers.emplace_back(o, path_of(o).lexically_normal());
    marks_.set(std::move(layers), geo_);
}

void OverlayTools::publish() {
    auto snapshot = std::make_shared<Snapshot>();
    for (const auto& o : overlays_)
        if (o.shown && o.kind != OverlayKind::marks) snapshot->overlays.push_back(o);
    snapshot->root = root_;
    snapshot->geo = geo_;
    {
        const std::lock_guard lock(mutex_);
        snapshot->version = snapshot_ ? snapshot_->version + 1 : 1;
        snapshot_ = std::move(snapshot);
        dirty_ = wanted_;
    }
    wake_.notify_all();
}

void OverlayTools::update(const OverlayFrame& frame) {
    frame_ = frame;
    const fs::path root = frame.project ? frame.project->root : fs::path{};
    const double now = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
    // The project tied to another place: none of the pictures holds.
    if (!(frame.geo == geo_)) {
        geo_ = frame.geo;
        {
            const std::lock_guard lock(mutex_);
            pictures_.clear();
        }
        last_want_ = -1.0;
        if (root == root_) publish();
    }
    if (root != root_) {
        root_ = root;
        folder_ = root.empty() ? fs::path{} : root / "Overlays";
        last_read_ = now;
        read();
    } else if (!folder_.empty() && now - last_read_ > 2.0 && !(ImGui::GetCurrentContext() && ImGui::IsAnyItemActive())) {
        // Changed by hand meanwhile: read again (the pictures only when they differ).
        last_read_ = now;
        std::vector<std::string> errors;
        auto again = read_overlays(folder_, errors);
        bool same = again.size() == overlays_.size() && errors == read_errors_;
        for (std::size_t i = 0; same && i < again.size(); ++i)
            same = again[i].name == overlays_[i].name && write_overlay(again[i]) == write_overlay(overlays_[i]);
        if (!same) {
            overlays_ = std::move(again);
            kept_ = overlays_;
            read_errors_ = std::move(errors);
            publish();
            tell_marks();
        }
        marks_.look_again();
    }
    marks_.update({.frame = frame.frame, .bridge = frame.bridge, .shown = frame.shown, .geo = geo_, .ground_version = frame.ground_version});
    const bool any = std::any_of(overlays_.begin(), overlays_.end(), [](const Overlay& o) { return o.shown && o.kind != OverlayKind::marks; });
    if (!frame.frame || !frame.frame->edit_camera.valid || !any || !frame.shown) return;
    const auto& camera = frame.frame->edit_camera;
    const auto origin = route_point(camera.origin);
    const RoutePoint eye{origin.x + camera.eye.x, origin.z + camera.eye.z};
    const Tile centre{static_cast<std::int32_t>(std::floor((eye.x + tile_size * 0.5) / tile_size)),
                      static_cast<std::int32_t>(std::floor((eye.z + tile_size * 0.5) / tile_size))};
    if (centre_ != centre) {
        centre_ = centre;
        const std::lock_guard lock(mutex_);
        wanted_.clear();
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) wanted_.insert({centre.first + dx, centre.second + dz});
        for (auto it = pictures_.begin(); it != pictures_.end();) it = wanted_.contains(it->first) ? std::next(it) : pictures_.erase(it);
        for (const auto& tile : wanted_)
            if (!pictures_.contains(tile)) dirty_.insert(tile);
        wake_.notify_all();
    }
    // The map tiles the view shows (asked again as the view moves; a few
    // times a second at most).
    if (now - last_want_ > 0.3 || now < last_want_) {
        last_want_ = now;
        OverlayView view;
        view.geo = geo_;
        view.eye = eye;
        view.eye_height = camera.origin.y + camera.eye.y;
        view.ground = view.eye_height - 2.0;
        if (frame.bridge && frame.bridge->ground_under)
            if (const auto hit = frame.bridge->ground_under(0.5f, 0.5f)) view.ground = hit->place.y;
        const glm::dmat4 projection = glm::perspective(static_cast<double>(camera.fov), static_cast<double>(camera.aspect), 0.5, 20000.0);
        view.view_projection = projection * glm::dmat4(camera.view) * glm::translate(glm::dmat4(1.0), glm::dvec3(camera.eye));
        view.fov = camera.fov;
        view.screen_height = frame.frame->texture_height > 0.0f ? frame.frame->texture_height : 720.0;
        for (const auto& o : overlays_) {
            if (!o.shown || o.kind != OverlayKind::tiles) continue;
            cache_->want(o.url, visible_tiles(view, o.max_zoom, 96));
        }
    }
    // Tiles come: the pictures under them worked out again.
    const auto arrived = cache_->take_arrived();
    if (!arrived.empty()) {
        const std::lock_guard lock(mutex_);
        for (const auto& tile : wanted_) {
            const auto box = terrain_tile_box(geo_, tile.first, tile.second);
            if (!box) continue;
            for (const auto& [_, key] : arrived)
                if (boxes_meet(*box, map_tile_box(key))) {
                    dirty_.insert(tile);
                    break;
                }
        }
        wake_.notify_all();
    }
}

std::shared_ptr<const TileImage> OverlayTools::image_of(const fs::path& file, std::string& error) {
    std::error_code ec;
    const auto time = fs::last_write_time(file, ec);
    if (ec) {
        error = "no file " + utf8(file);
        return nullptr;
    }
    {
        const std::lock_guard lock(mutex_);
        if (const auto found = images_.find(file); found != images_.end() && found->second.time == time) {
            error = found->second.error;
            return found->second.image;
        }
    }
    Image entry;
    entry.time = time;
    const auto ext = file.extension().string();
    std::string lower;
    for (const char c : ext) lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::ifstream in(file, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto decoded = lower == ".jpg" || lower == ".jpeg" ? formats::decode_jpeg(bytes) : formats::decode_png(bytes);
    if (decoded.ok()) {
        auto image = std::make_shared<TileImage>();
        image->width = decoded.image->width;
        image->height = decoded.image->height;
        image->pixels = std::move(decoded.image->pixels);
        entry.image = std::move(image);
    } else {
        entry.error = "cannot read " + utf8(file) + ": " + decoded.error;
    }
    error = entry.error;
    auto image = entry.image;
    const std::lock_guard lock(mutex_);
    images_[file] = std::move(entry);
    return image;
}

bool OverlayTools::work_one() {
    Tile tile;
    std::shared_ptr<const Snapshot> snapshot;
    {
        const std::lock_guard lock(mutex_);
        if (dirty_.empty() || !snapshot_) return false;
        // The camera's tile first, then the others.
        auto pick = dirty_.begin();
        if (centre_)
            for (auto it = dirty_.begin(); it != dirty_.end(); ++it)
                if (std::abs(it->first - centre_->first) + std::abs(it->second - centre_->second)
                    < std::abs(pick->first - centre_->first) + std::abs(pick->second - centre_->second))
                    pick = it;
        tile = *pick;
        dirty_.erase(pick);
        snapshot = snapshot_;
    }
    std::vector<OverlayLayer> layers;
    for (const auto& o : snapshot->overlays) {
        OverlayLayer layer;
        layer.opacity = o.opacity;
        if (o.kind == OverlayKind::tiles) {
            layer.cache = cache_.get();
            layer.url = o.url;
            layer.max_zoom = o.max_zoom;
        } else {
            std::string error;
            layer.image = image_of(o.image.empty() ? fs::path{} : (core::utf8_path(o.image).is_absolute() ? core::utf8_path(o.image) : snapshot->root / core::utf8_path(o.image)),
                                   error);
            if (!layer.image) continue;
            if (!o.corners) {
                std::string why;
                layer.pins = pin_map(o.pins, why);
                if (!layer.pins) continue;
            }
            layer.corners = o.corners;
            layer.projection = o.projection;
        }
        layers.push_back(std::move(layer));
    }
    auto pixels = overlay_picture(snapshot->geo, tile.first, tile.second, picture_size_, layers);
    std::shared_ptr<OverlayPicture> picture;
    bool any = false;
    for (std::size_t i = 3; i < pixels.size() && !any; i += 4) any = pixels[i] != 0;
    if (any) {
        picture = std::make_shared<OverlayPicture>();
        picture->tile_x = tile.first;
        picture->tile_z = tile.second;
        picture->size = picture_size_;
        picture->levels = picture_levels(std::move(pixels), picture_size_);
    }
    const std::lock_guard lock(mutex_);
    if (snapshot_ == snapshot && wanted_.contains(tile)) {
        if (picture) pictures_[tile] = std::move(picture);
        else pictures_.erase(tile);
    }
    return true;
}

void OverlayTools::work() {
    for (;;) {
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stop_ || (!dirty_.empty() && snapshot_); });
            if (stop_) return;
        }
        (void)work_one();
    }
}

void OverlayTools::work_now() {
    while (work_one()) {
    }
}

std::vector<std::shared_ptr<const OverlayPicture>> OverlayTools::pictures() const {
    std::vector<std::shared_ptr<const OverlayPicture>> out;
    if (!frame_.shown) return out;
    const std::lock_guard lock(mutex_);
    for (const auto& [tile, picture] : pictures_)
        if (wanted_.contains(tile)) out.push_back(picture);
    return out;
}

std::vector<std::string> OverlayTools::attributions() const {
    std::vector<std::string> out;
    if (!frame_.shown) return out;
    for (const auto& o : overlays_) {
        if (!o.shown || o.kind != OverlayKind::tiles) continue;
        const auto text = overlay_attribution(o);
        if (!text.empty() && std::find(out.begin(), out.end(), text) == out.end()) out.push_back(text);
    }
    return out;
}

void OverlayTools::draw_in_picture(const ImVec2 pos, const ImVec2 size) {
    marks_.draw_in_picture(pos, size);
    const auto lines = attributions();
    if (lines.empty() || size.x < 40.0f || size.y < 20.0f) return;
    std::string text;
    for (const auto& line : lines) text += (text.empty() ? "" : "; ") + line;
    auto* draw = ImGui::GetWindowDrawList();
    const float pad = 4.0f;
    const float wrap = (std::max)(size.x - 4.0f * pad, 20.0f);
    const ImVec2 extent = ImGui::CalcTextSize(text.c_str(), nullptr, false, wrap);
    const ImVec2 lo{pos.x + size.x - extent.x - 2.0f * pad, pos.y + size.y - extent.y - 2.0f * pad};
    draw->AddRectFilled(lo, {pos.x + size.x, pos.y + size.y}, IM_COL32(255, 255, 255, 200));
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {lo.x + pad, lo.y + pad}, IM_COL32(20, 20, 20, 255), text.c_str(), nullptr, wrap);
}

const Overlay* OverlayTools::kept(const std::string& name) const {
    const auto found = std::find_if(kept_.begin(), kept_.end(), [&](const Overlay& o) { return o.name == name; });
    return found == kept_.end() ? nullptr : &*found;
}

// The step's files, then its overlays; what it takes away last. A file
// changed since by another hand is left there.
bool OverlayTools::apply(const Step& step, const bool forward, std::string& error) {
    if (step.folder != folder_) {
        error = "another project is open";
        return false;
    }
    for (const auto& change : step.files) {
        const auto& to = forward ? change.after : change.before;
        if (to && !same_file(change.file, *to) && !write_file(change.file, *to, error)) return false;
    }
    for (const auto& change : step.overlays) {
        const auto& to = forward ? change.after : change.before;
        if (to && !save_overlay(folder_, *to, error)) return false;
        std::string gone_already;
        if (!to) (void)delete_overlay(folder_, change.name, gone_already);
    }
    for (const auto& change : step.files) {
        const auto& to = forward ? change.after : change.before;
        const auto& from = forward ? change.before : change.after;
        std::error_code ec;
        if (!to && from && same_file(change.file, *from)) fs::remove(change.file, ec);
    }
    const auto picture = [](const std::optional<Overlay>& o) { return o && o->kind != OverlayKind::marks; };
    read(std::any_of(step.overlays.begin(), step.overlays.end(), [&](const Change& c) { return picture(c.before) || picture(c.after); }));
    return true;
}

std::string OverlayTools::commit(const std::string& name, Step step, const bool by_tool) {
    step.folder = folder_;
    std::string error;
    if (!apply(step, true, error)) {
        read();
        return error;
    }
    last_error_.clear();
    if (!frame_.undo) return {};
    std::size_t bytes = 1024;
    for (const auto& file : step.files) bytes += (file.before ? file.before->size() : 0) + (file.after ? file.after->size() : 0);
    const auto shared = std::make_shared<const Step>(std::move(step));
    const auto way = [this, shared](const bool forward) {
        return [this, shared, forward] {
            std::string why;
            if (apply(*shared, forward, why)) return true;
            last_error_ = why;
            return false;
        };
    };
    frame_.undo->push({.name = (by_tool ? "MCP: " : "") + name, .bytes = bytes, .try_undo = way(false), .try_redo = way(true)});
    return {};
}

std::string OverlayTools::put(const Overlay& overlay, const bool by_tool) {
    if (folder_.empty()) return "no project is open";
    if (!overlay_name_ok(overlay.name)) return "a name of letters, digits, '-', '_' and spaces";
    // Checked as it would be read back.
    std::string error;
    auto checked = read_overlay(write_overlay(overlay), overlay.name, error);
    if (!checked) return error;
    Step step;
    step.overlays.push_back({.name = overlay.name, .before = {}, .after = std::move(checked)});
    if (const auto* before = kept(overlay.name)) step.overlays.back().before = *before;
    const bool made = !step.overlays.back().before;
    return commit(made ? trf("Add the overlay %s", overlay.name.c_str()) : trf("Change the overlay %s", overlay.name.c_str()), std::move(step), by_tool);
}

std::string OverlayTools::remove(const std::string& name, const bool by_tool) {
    if (folder_.empty()) return "no project is open";
    const auto* before = kept(name);
    if (!before) return "no overlay " + name;
    Step step;
    step.overlays.push_back({.name = name, .before = *before, .after = {}});
    // A layer of marks goes with its copy of the file, unless another shows it.
    if (before->kind == OverlayKind::marks) {
        const auto file = path_of(*before).lexically_normal();
        const bool ours = file.parent_path() == folder_.lexically_normal();
        const bool shared = std::any_of(kept_.begin(), kept_.end(), [&](const Overlay& o) {
            return o.name != name && o.kind == OverlayKind::marks && path_of(o).lexically_normal() == file;
        });
        if (ours && !shared)
            if (auto bytes = read_file(file)) step.files.push_back({.file = file, .before = std::make_shared<const std::string>(std::move(*bytes)), .after = {}});
    }
    return commit(trf("Delete the overlay %s", name.c_str()), std::move(step), by_tool);
}

std::string OverlayTools::status_line(const Overlay& o) {
    if (o.kind == OverlayKind::marks) return marks_status(o);
    if (o.kind == OverlayKind::tiles) return trf("Map tiles from %s, zoom up to %d.", o.url.c_str(), o.max_zoom);
    std::string error;
    const auto image = image_of(image_path(o.image), error);
    if (!image) return trf("The image is not read: %s", error.c_str());
    if (o.corners)
        return trf("Image %u x %u, tied by its corners: north %.6f, south %.6f, west %.6f, east %.6f.", image->width, image->height,
                   o.corners->north, o.corners->south, o.corners->west, o.corners->east);
    return trf("Image %u x %u, tied by %zu pins.", image->width, image->height, o.pins.size());
}

void OverlayTools::add_ui() {
    auto& a = *add_;
    (void)input_text(tr("Name (the file Overlays/<name>.overlay.json5)"), "##overlay_name", a.name);
    ImGui::RadioButton(tr("One's own image (PNG or JPG)"), &a.kind, 0);
    ImGui::RadioButton(tr("Map tiles (XYZ; OpenStreetMap's by default)"), &a.kind, 1);
    if (a.kind == 0) {
        label_line(tr("Image file: in the project or a full path"));
        char image[1024];
        std::snprintf(image, sizeof image, "%s", a.image.c_str());
        if (file_field(frame_.bridge, "##overlay_image", image, sizeof image, tr("Images"), "*.png;*.jpg;*.jpeg")) a.image = image;
        ImGui::RadioButton(tr("Tied by its corners' latitude and longitude"), &a.tie, 0);
        ImGui::RadioButton(tr("Tied by 2 or 3 pins (an image pixel on a route place)"), &a.tie, 1);
        if (a.tie == 0) {
            label_line(tr("North edge (degrees of latitude)"));
            ImGui::InputDouble("##north", &a.north, 0.0, 0.0, "%.7f");
            label_line(tr("South edge (degrees of latitude)"));
            ImGui::InputDouble("##south", &a.south, 0.0, 0.0, "%.7f");
            label_line(tr("West edge (degrees of longitude)"));
            ImGui::InputDouble("##west", &a.west, 0.0, 0.0, "%.7f");
            label_line(tr("East edge (degrees of longitude)"));
            ImGui::InputDouble("##east", &a.east, 0.0, 0.0, "%.7f");
            ImGui::RadioButton(tr("Rows as a web map's (Mercator)"), &a.projection, 0);
            ImGui::RadioButton(tr("Rows even in degrees"), &a.projection, 1);
        } else {
            ImGui::RadioButton(tr("2 pins: moved, turned, scaled"), &a.pin_count, 2);
            ImGui::RadioButton(tr("3 pins: also skewed"), &a.pin_count, 3);
            for (int i = 0; i < a.pin_count; ++i) {
                ImGui::PushID(i);
                ui::wrapped_text(trf("Pin %d", i + 1).c_str());
                label_line(tr("Image pixel: x from the left, y from the top"));
                double uv[2] = {a.pins[i].u, a.pins[i].v};
                if (ImGui::InputScalarN("##uv", ImGuiDataType_Double, uv, 2, nullptr, nullptr, "%.1f")) a.pins[i].u = uv[0], a.pins[i].v = uv[1];
                label_line(tr("Route place: tile x, tile z"));
                int tile[2] = {a.pin_tile_x[i], a.pin_tile_z[i]};
                if (ImGui::InputInt2("##tile", tile)) a.pin_tile_x[i] = tile[0], a.pin_tile_z[i] = tile[1];
                label_line(tr("Metres east and north of the tile's centre"));
                double xz[2] = {a.pin_x[i], a.pin_z[i]};
                if (ImGui::InputScalarN("##xz", ImGuiDataType_Double, xz, 2, nullptr, nullptr, "%.2f")) a.pin_x[i] = xz[0], a.pin_z[i] = xz[1];
                if (ImGui::Button(tr("This pin: the ground under the picture's centre")) && frame_.bridge && frame_.bridge->ground_under) {
                    if (const auto hit = frame_.bridge->ground_under(0.5f, 0.5f)) {
                        a.pin_tile_x[i] = hit->place.tile_x;
                        a.pin_tile_z[i] = hit->place.tile_z;
                        a.pin_x[i] = hit->place.x;
                        a.pin_z[i] = hit->place.z;
                    }
                }
                ImGui::PopID();
            }
        }
    } else {
        (void)input_text(tr("Tiles' address ({z}, {x}, {y}; https only)"), "##overlay_url", a.url);
        label_line(tr("Largest zoom"));
        ImGui::InputInt("##max_zoom", &a.max_zoom);
        a.max_zoom = std::clamp(a.max_zoom, 0, 22);
        (void)input_text(tr("Attribution (shown in the picture's corner)"), "##overlay_attribution", a.attribution);
    }
    label_line(tr("Opacity"));
    ImGui::SliderFloat("##overlay_opacity", &a.opacity, 0.05f, 1.0f, "%.2f");
    // In Russian it reads as the header above it: an id of its own, else the click is the header's.
    if (ImGui::Button((std::string(tr("Add the overlay")) + "###add_overlay").c_str())) {
        Overlay o;
        o.name = a.name;
        o.kind = a.kind == 0 ? OverlayKind::image : OverlayKind::tiles;
        o.opacity = a.opacity;
        o.order = overlays_.empty() ? 0 : overlays_.back().order + 1;
        if (o.kind == OverlayKind::image) {
            o.image = a.image;
            if (a.tie == 0) {
                o.corners = GeoBox{.north = a.north, .south = a.south, .west = a.west, .east = a.east};
                o.projection = a.projection == 0 ? OverlayProjection::mercator : OverlayProjection::degrees;
            } else {
                for (int i = 0; i < a.pin_count; ++i)
                    o.pins.push_back({.u = a.pins[i].u,
                                      .v = a.pins[i].v,
                                      .place = {a.pin_tile_x[i] * tile_size + a.pin_x[i], a.pin_tile_z[i] * tile_size + a.pin_z[i]}});
            }
        } else {
            o.url = a.url;
            o.max_zoom = a.max_zoom;
            o.attribution = a.attribution;
        }
        const auto error = std::any_of(overlays_.begin(), overlays_.end(), [&](const Overlay& x) { return x.name == o.name; })
                               ? std::string(tr("an overlay of that name is there already"))
                               : put(o);
        a.result = error.empty() ? trf("Added: %s", o.name.c_str()) : trf("Not added: %s", error.c_str());
    }
    if (!a.result.empty()) ui::wrapped_hint(a.result.c_str());
}

void OverlayTools::draw_window() {
    if (!window_open_) return;
    ui::dockable_next_window();
    ImGui::SetNextWindowSize({380.0f, 560.0f}, ImGuiCond_FirstUseEver);
    const std::string title = std::string(tr("Map overlays")) + "###editor_overlays";
    if (!ImGui::Begin(title.c_str(), &window_open_)) {
        ImGui::End();
        return;
    }
    if (folder_.empty()) {
        ui::wrapped_hint(tr("Overlays belong to a project: open one."));
        ImGui::End();
        return;
    }
    ui::wrapped_hint(tr("Pictures, marks and lines over the ground, seen in the editor only."));
    if (!frame_.shown) ui::wrapped_hint(tr("Hidden: Show > Map overlays shows them."));
    if (overlays_.empty()) ui::wrapped_text(tr("No overlays yet."));
    bool changed = false;
    for (std::size_t i = 0; i < overlays_.size(); ++i) {
        auto& o = overlays_[i];
        const bool marks = o.kind == OverlayKind::marks;
        std::vector<Overlay> beside; // changed with it: the order's
        ImGui::PushID(o.name.c_str());
        ImGui::Separator();
        bool shown = o.shown;
        // The state in the label: a hidden one says so.
        const auto label = shown ? trf("%s: shown", o.name.c_str()) : trf("%s: hidden", o.name.c_str());
        if (ui::wrapped_checkbox((label + "###shown").c_str(), &shown)) {
            o.shown = shown;
            changed = true;
        }
        ui::wrapped_text(status_line(o).c_str());
        label_line(tr("Opacity"));
        float opacity = static_cast<float>(o.opacity);
        if (ImGui::SliderFloat("##opacity", &opacity, 0.05f, 1.0f, "%.2f")) {
            o.opacity = opacity;
            if (marks) tell_marks();
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
        if (marks && marks_ui(o)) changed = true;
        // The order: drawn over the ones above it in the list.
        ImGui::BeginDisabled(i == 0);
        if (ImGui::Button(tr("Lower (drawn under)")) && i > 0) {
            std::swap(o.order, overlays_[i - 1].order);
            if (o.order == overlays_[i - 1].order) --o.order;
            beside.push_back(overlays_[i - 1]);
            changed = true;
        }
        ImGui::EndDisabled();
        ui::same_line_for(tr("Higher (drawn over)"));
        ImGui::BeginDisabled(i + 1 >= overlays_.size());
        if (ImGui::Button(tr("Higher (drawn over)")) && i + 1 < overlays_.size()) {
            std::swap(o.order, overlays_[i + 1].order);
            if (o.order == overlays_[i + 1].order) ++o.order;
            beside.push_back(overlays_[i + 1]);
            changed = true;
        }
        ImGui::EndDisabled();
        ui::same_line_for(tr("Delete"));
        if (ImGui::Button(tr("Delete"))) ImGui::OpenPopup("##delete");
        if (ImGui::BeginPopup("##delete")) {
            ui::wrapped_text((marks ? trf("Delete the layer %s with its copy of the file?", o.name.c_str())
                                    : trf("Delete the overlay %s (its file; the image stays)?", o.name.c_str()))
                                 .c_str());
            if (ImGui::Button(tr("Delete"))) {
                const auto name = o.name;
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
                ImGui::PopID();
                last_error_ = remove(name);
                ImGui::End();
                return;
            }
            ImGui::SameLine();
            if (ImGui::Button(tr("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopID();
        if (changed) {
            beside.push_back(o);
            Step step;
            for (auto& after : beside) {
                const auto* before = kept(after.name);
                step.overlays.push_back({.name = after.name, .before = before ? std::optional(*before) : std::nullopt, .after = std::move(after)});
            }
            const auto name = step.overlays.back().name;
            last_error_ = commit(trf("Change the overlay %s", name.c_str()), std::move(step));
            break;
        }
    }
    for (const auto& error : read_errors_) ui::wrapped_hint(trf("Not read: %s", error.c_str()).c_str());
    if (!last_error_.empty()) ui::wrapped_hint(last_error_.c_str());

    // The map tiles: OSM's rules, the cache.
    const bool any_tiles = std::any_of(overlays_.begin(), overlays_.end(), [](const Overlay& o) { return o.kind == OverlayKind::tiles; });
    if (any_tiles) {
        ImGui::Separator();
        const auto s = cache_->status();
        ui::wrapped_text(trf("Map tiles: %zu in memory, %zu waiting; this run %zu loaded, %zu checked again, %zu failed.", s.in_memory, s.waiting,
                             s.fetched, s.revalidated, s.failed)
                             .c_str());
        if (!s.last_error.empty()) ui::wrapped_hint(trf("Last failure: %s", s.last_error.c_str()).c_str());
        ui::wrapped_hint(trf("Only the tiles in view are loaded; kept in %s.",
                             utf8(cache_->folder()).c_str())
                             .c_str());
        if (std::any_of(overlays_.begin(), overlays_.end(), [](const Overlay& o) { return o.kind == OverlayKind::tiles && osm_server(o.url); }))
            ui::wrapped_text(trf("A mistake on the map: report it at %s", osm_fix_the_map).c_str());
    }
    ImGui::Spacing();
    add_marks_ui();
    if (ImGui::CollapsingHeader(tr("Add an overlay"))) add_ui();
    ImGui::End();
}

// MCP

void OverlayTools::add_tools(mcp::Endpoint& endpoint) {
    using mcp::enum_schema;
    using mcp::object_schema;
    using mcp::typed_schema;
    endpoint.add_tool({
        .name = "terrain_overlay",
        .title = "Map overlays",
        .description =
            "The project's map overlays (docs/editor.md 3.4): pictures over the ground in the Edit picture, never built into the "
            "route. action list: each overlay and the tile cache's counts; add: a new one (name; kind image: image (a file in the "
            "project or a full path) tied by corners {north, south, west, east} (degrees, projection mercator or degrees) or by "
            "pins [{u, v, tile_x, tile_z, x, z}] (2 or 3: an image pixel on a route place); kind tiles: url ({z} {x} {y}, https; "
            "OpenStreetMap's by default), max_zoom, attribution); set: the given fields of one (shown, opacity 0..1, order, ...); "
            "remove: one. Map tiles load only for what the Edit view shows. kind marks: marks and lines out of a .gpx, .kml or .kmz "
            "file, copied into the project; colour #rrggbb of what has none in the file (own_colours false: of all). marks: such a "
            "layer's marks and lines (query: words of their name, folder or description; limit); show: the Edit camera over its "
            "mark or line (index as marks gives it, line true for a line), or over the file's middle. Each change is a step of the undo.",
        .input_schema = object_schema({{"action", enum_schema({"list", "add", "set", "remove", "marks", "show"}, "What to do.")},
                                       {"name", typed_schema("string", "The overlay (its file's name).")},
                                       {"kind", enum_schema({"image", "tiles", "marks"}, "add: an image, map tiles, or marks and lines.")},
                                       {"file", typed_schema("string", "The .gpx, .kml or .kmz: a full path, or in the project.")},
                                       {"colour", typed_schema("string", "The layer's colour, #rrggbb.")},
                                       {"own_colours", typed_schema("boolean", "The colours the file gives are kept.")},
                                       {"query", typed_schema("string", "marks: only those with these words.")},
                                       {"limit", typed_schema("number", "marks: at most so many (50).")},
                                       {"index", typed_schema("number", "show: which mark or line.")},
                                       {"line", typed_schema("boolean", "show: a line, not a mark.")},
                                       {"shown", typed_schema("boolean", "Drawn.")},
                                       {"opacity", typed_schema("number", "0..1.")},
                                       {"order", typed_schema("number", "Larger drawn over smaller.")},
                                       {"image", typed_schema("string", "The image file.")},
                                       {"corners", typed_schema("object", "{north, south, west, east}: degrees of the image's edges.")},
                                       {"projection", enum_schema({"mercator", "degrees"}, "How the image's rows lie between its corners.")},
                                       {"pins", typed_schema("array", "[{u, v, tile_x, tile_z, x, z}]: 2 or 3.")},
                                       {"url", typed_schema("string", "The tiles' address.")},
                                       {"max_zoom", typed_schema("number", "The tiles' largest zoom.")},
                                       {"attribution", typed_schema("string", "Shown in the picture's corner with the tiles.")}},
                                      {"action"}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                const auto* action_value = args.find("action");
                const std::string action = action_value && action_value->is_string() ? action_value->string : std::string();
                const auto* name_value = args.find("name");
                const std::string name = name_value && name_value->is_string() ? name_value->string : std::string();
                if (action == "list") {
                    json5::Value list = mcp::array_value();
                    for (const auto& o : overlays_) {
                        auto item = overlay_json(o);
                        mcp::set_member(item, "name", mcp::string_value(o.name));
                        mcp::set_member(item, "status", mcp::string_value(status_line(o)));
                        if (o.kind == OverlayKind::marks)
                            if (const auto far = marks_far(o.name)) mcp::set_member(item, "metres_from_route", mcp::number_value(std::round(*far)));
                        list.items.push_back(std::move(item));
                    }
                    const auto s = cache_->status();
                    json5::Value out = mcp::object_value({{"overlays", std::move(list)},
                                                          {"project", mcp::boolean_value(!folder_.empty())},
                                                          {"shown", mcp::boolean_value(frame_.shown)}});
                    mcp::set_member(out, "tiles",
                                    mcp::object_value({{"in_memory", mcp::number_value(static_cast<double>(s.in_memory))},
                                                       {"waiting", mcp::number_value(static_cast<double>(s.waiting))},
                                                       {"fetched", mcp::number_value(static_cast<double>(s.fetched))},
                                                       {"revalidated", mcp::number_value(static_cast<double>(s.revalidated))},
                                                       {"failed", mcp::number_value(static_cast<double>(s.failed))},
                                                       {"last_error", mcp::string_value(s.last_error)}}));
                    json5::Value lines = mcp::array_value();
                    for (const auto& line : attributions()) lines.items.push_back(mcp::string_value(line));
                    mcp::set_member(out, "attribution", std::move(lines));
                    {
                        const std::lock_guard lock(mutex_);
                        mcp::set_member(out, "pictures", mcp::number_value(static_cast<double>(pictures_.size())));
                    }
                    return reply(mcp::text_result(json5::write(out, {.strict = true})));
                }
                if (folder_.empty()) return reply(mcp::text_result("no project is open", true));
                if (action == "remove") {
                    const auto error = remove(name, true);
                    return reply(error.empty() ? mcp::text_result("removed " + name) : mcp::text_result(error, true));
                }
                const auto number = [&](const char* key) -> std::optional<std::size_t> {
                    const auto* value = args.find(key);
                    if (!value || !value->is_number() || !(value->number >= 0.0 && value->number < 1e9)) return std::nullopt;
                    return static_cast<std::size_t>(value->number);
                };
                if (action == "marks" || action == "show") {
                    const auto found = std::find_if(overlays_.begin(), overlays_.end(), [&](const Overlay& o) { return o.name == name; });
                    if (found == overlays_.end() || found->kind != OverlayKind::marks) return reply(mcp::text_result("no layer of marks " + name, true));
                    const auto* file = marks_.file(name);
                    if (!file || !file->placed) return reply(mcp::text_result(file && file->waiting ? "the file is still being read" : status_line(*found), true));
                    if (action == "marks") {
                        const auto* query = args.find("query");
                        return reply(mcp::text_result(json5::write(
                            marks_json(*found, query && query->is_string() ? query->string : std::string(), number("limit").value_or(50)), {.strict = true})));
                    }
                    const auto* line = args.find("line");
                    const auto error = show_marks(name, number("index"), line && line->is_boolean() && line->boolean);
                    return reply(error.empty() ? mcp::text_result("shown") : mcp::text_result(error, true));
                }
                if (action != "add" && action != "set") return reply(mcp::text_result("action: list, add, set, remove, marks or show", true));
                const auto existing = std::find_if(overlays_.begin(), overlays_.end(), [&](const Overlay& o) { return o.name == name; });
                if (action == "add" && existing != overlays_.end()) return reply(mcp::text_result("an overlay " + name + " is there already", true));
                if (action == "set" && existing == overlays_.end()) return reply(mcp::text_result("no overlay " + name, true));
                // The fields given over the overlay's (a new one's defaults: OSM's tiles' address and attribution).
                Overlay base;
                if (existing != overlays_.end()) {
                    base = *existing;
                } else {
                    base.order = overlays_.empty() ? 0 : overlays_.back().order + 1;
                    base.attribution = osm_attribution;
                }
                if (const auto* kind = args.find("kind"); kind && kind->is_string())
                    base.kind = kind->string == "tiles" ? OverlayKind::tiles : kind->string == "marks" ? OverlayKind::marks : OverlayKind::image;
                // A new layer of marks: its look, then its file, read and copied.
                const bool new_marks = action == "add" && base.kind == OverlayKind::marks;
                if (new_marks) {
                    base = next_marks();
                    base.file = "x";
                }
                auto merged = overlay_json(base);
                if (base.kind == OverlayKind::image && !merged.find("image")) mcp::set_member(merged, "image", mcp::string_value(""));
                for (const auto& [key, value] : args.members) {
                    if (key == "action" || key == "name" || (new_marks && key == "file")) continue;
                    if (key == "corners") {
                        // Corners given: the pins dropped (and the other way round).
                        std::erase_if(merged.members, [](const auto& m) { return m.first == "pins"; });
                    } else if (key == "pins") {
                        std::erase_if(merged.members, [](const auto& m) { return m.first == "corners"; });
                    }
                    mcp::set_member(merged, key, value);
                }
                std::string error;
                auto overlay = read_overlay(json5::write(merged), name, error);
                if (!overlay) return reply(mcp::text_result("not kept: " + error, true));
                if (new_marks) {
                    const auto* file = args.find("file");
                    if (!file || !file->is_string() || file->string.empty()) return reply(mcp::text_result("file: a .gpx, .kml or .kmz", true));
                    std::string added;
                    error = add_marks(core::utf8_path(file->string), *overlay, true, &added);
                    return reply(error.empty() ? mcp::text_result("added " + added) : mcp::text_result("not added: " + error, true));
                }
                error = put(*overlay, true);
                if (!error.empty()) return reply(mcp::text_result("not kept: " + error, true));
                return reply(mcp::text_result((action == "add" ? "added " : "changed ") + name));
            },
    });
}

} // namespace openrts::editor
