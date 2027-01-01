// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "ground_covers.hpp"

#include <openrts/assets/thumbnail.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/materials.hpp>
#include <openrts/project/project.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include "import_files.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <system_error>
#include <utility>

namespace openrts::editor {

namespace fs = std::filesystem;
namespace look = ui::look;
using ui::tr;
using ui::trf;

namespace {

constexpr const char* picture_kinds[] = {".png", ".jpg", ".jpeg", ".tga", ".bmp", ".ace"};
constexpr float rough = 0.9f; // a ground's roughness, till its author says

[[nodiscard]] std::string stem_of(const std::string& file) {
    const auto dot = file.rfind('.');
    return dot == std::string::npos ? file : file.substr(0, dot);
}

// A picture's cover as its material's text: the picture and, of its kin by
// their names (moss_color.png, moss_normal.png), what a terrain layer reads.
[[nodiscard]] std::string material_text(const std::string& picture, MapSet set, const std::string& material) {
    formats::MaterialPatch patch;
    patch.base_color = formats::MaterialMap{.path = source_file(picture)};
    patch.roughness = rough;
    patch.metallic = 0.0f;
    set.base_color.clear();
    set.ao.clear();
    set.roughness.clear();
    set.metallic.clear();
    set.emissive.clear();
    take_map_set(patch, set, material);
    return formats::write_material(patch, "openRTS material (docs/pbr-materials.md).");
}

// Of a set (moss_color.png, moss_normal.png) the pictures that are not its colour.
[[nodiscard]] bool another_map(const std::string& picture, const MapSet& set) {
    return set.size() > 0 && core::fold_case(set.base_color) != core::fold_case(picture);
}

[[nodiscard]] float to_srgb(const float linear) {
    const float v = std::clamp(linear, 0.0f, 1.0f);
    return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
}

[[nodiscard]] std::string hex(const std::uint64_t value) {
    char text[20];
    std::snprintf(text, sizeof text, "%llx", static_cast<unsigned long long>(value));
    return text;
}

// A file of Content's as the build is given it.
[[nodiscard]] project::Source content_source(const project::Project& project, const fs::path& file) {
    auto path = core::path_text(file.lexically_relative(project.content()));
    std::replace(path.begin(), path.end(), '\\', '/');
    return {project::Root::content, std::move(path)};
}

} // namespace

GroundCovers::~GroundCovers() {
    stop_ = true;
    if (reading_.valid()) reading_.wait();
}

bool GroundCovers::picture_file(const fs::path& file) {
    const auto kind = core::fold_case(core::path_text(file.extension()));
    return std::any_of(std::begin(picture_kinds), std::end(picture_kinds), [&](const char* k) { return kind == k; });
}

std::string GroundCovers::shown_name(const GroundCoverItem& item) {
    return item.grid ? std::string(tr("Grid, 10 m")) : item.name;
}

const GroundCoverItem* GroundCovers::find(const std::string_view source) const {
    const auto folded = core::fold_case(source);
    const auto it = std::find_if(items_.begin(), items_.end(), [&](const GroundCoverItem& item) { return core::fold_case(item.source) == folded; });
    return it == items_.end() ? nullptr : &*it;
}

// ---- The list ---------------------------------------------------------------

GroundCovers::Read GroundCovers::read(const fs::path& content, const std::string& folder, const bool all, const std::vector<std::string>& used,
                                      const std::atomic<bool>* stop) {
    Read out;
    std::set<std::string> listed;
    const auto take_folder = [&](const std::string& prefix, const bool own) {
        const auto root = prefix.empty() ? content : content / core::utf8_path(prefix.substr(0, prefix.size() - 1));
        std::error_code ec;
        if (!fs::is_directory(root, ec)) return;
        auto found = read_materials(root, stop);
        const auto in_folder = [&](const std::string& source) { return own || core::fold_case(prefix + source).starts_with(core::fold_case(folder)); };
        std::set<std::string> taken; // pictures materials have
        for (const auto& item : found.items) {
            for (const auto* map : {&item.patch.base_color, &item.patch.orm, &item.patch.ao_map, &item.patch.roughness_map, &item.patch.metallic_map, &item.patch.normal,
                                    &item.patch.emissive, &item.patch.height})
                if (*map && !(*map)->path.empty()) taken.insert(core::fold_case(project::rebased_path((*map)->path, source_folder(item.source), {})));
            if (!item.picture.empty()) taken.insert(core::fold_case(item.picture));
            if (!listed.insert(core::fold_case(prefix + item.source)).second) continue;
            GroundCoverItem cover{.source = prefix + item.source, .name = item.name, .error = item.error, .key = item.key, .own = in_folder(item.source)};
            cover.grid = cover.own && source_file(item.source) == project::ground_grid_material;
            const auto picture = item.patch.base_color ? project::rebased_path(item.patch.base_color->path, source_folder(item.source), {}) : item.picture;
            if (!picture.empty()) cover.picture = content_path(root, picture);
            else if (item.patch.base_color_factor)
                for (std::size_t i = 0; i < 3; ++i) cover.colour[i] = to_srgb((*item.patch.base_color_factor)[i]);
            out.items.push_back(std::move(cover));
        }
        if (!own) return;
        // The folder's pictures with no material: covers all the same.
        for (const auto& image : found.images) {
            if (taken.contains(core::fold_case(image.source))) continue;
            const auto set = map_set(image.source, found.images);
            if (another_map(image.source, set)) continue;
            const auto material = stem_of(image.source) + std::string(project::material_file_suffix);
            const auto file = content_path(root, material);
            if (file.empty() || fs::exists(file, ec)) continue;
            out.make.push_back({.file = file, .before = std::nullopt, .after = material_text(image.source, set, material)});
            out.made.push_back(stem_of(source_file(image.source)));
            taken.insert(core::fold_case(image.source));
        }
    };
    take_folder(folder, true);
    if (all) take_folder("", false);
    else take_folder("TERRTEX/", false);
    // Those the ground has from elsewhere.
    for (const auto& source : used) {
        if (listed.contains(core::fold_case(source))) continue;
        const auto text = read_text(content_path(content, source));
        if (!text) continue;
        listed.insert(core::fold_case(source));
        const auto parsed = formats::parse_material(*text, source, true);
        GroundCoverItem cover{.source = source, .name = source_file(source), .error = parsed.error, .key = core::hash64(*text)};
        if (cover.name.ends_with(project::material_file_suffix)) cover.name.resize(cover.name.size() - project::material_file_suffix.size());
        if (parsed.patch.base_color && !parsed.patch.base_color->path.empty())
            cover.picture = content_path(content, project::rebased_path(parsed.patch.base_color->path, source_folder(source), {}));
        else if (parsed.patch.base_color_factor)
            for (std::size_t i = 0; i < 3; ++i) cover.colour[i] = to_srgb((*parsed.patch.base_color_factor)[i]);
        out.items.push_back(std::move(cover));
    }
    std::stable_sort(out.items.begin(), out.items.end(), [](const GroundCoverItem& a, const GroundCoverItem& b) {
        const auto place = [](const GroundCoverItem& item) { return item.grid ? 1 : item.own ? 0 : 2; };
        return std::pair(place(a), core::fold_case(a.name)) < std::pair(place(b), core::fold_case(b.name));
    });
    return out;
}

void GroundCovers::take(Read found) {
    items_ = std::move(found.items);
    listed_ = true;
    list_key_.clear();
    for (const auto& item : items_) list_key_ += item.source + "\n" + hex(item.key) + "\n";
    if (found.make.empty()) return;
    std::string error;
    if (!apply_changes(found.make, false, error)) {
        news_ = error;
        return;
    }
    news_ = found.made.size() == 1 ? trf("New cover: %s", found.made.front().c_str()) : trf("New covers: %zu", found.made.size());
    std::vector<project::Source> changed;
    for (const auto& change : found.make) changed.push_back(content_source(*frame_.project, change.file));
    if (frame_.build) frame_.build(std::move(changed));
    again_ = true;
}

void GroundCovers::update(Frame frame) {
    frame_ = std::move(frame);
    const auto root = frame_.project ? core::path_text(frame_.project->root) : std::string();
    if (root != project_) {
        stop_ = true;
        if (reading_.valid()) reading_.wait();
        reading_ = {};
        stop_ = false;
        project_ = root;
        items_.clear();
        list_key_.clear();
        listed_ = false;
        again_ = true;
        news_.clear();
    }
    if (!frame_.project) return;
    folder_ = core::path_text(frame_.project->ground().lexically_relative(frame_.project->content()));
    if (!folder_.empty() && !folder_.ends_with('/')) folder_ += '/';
    if (reading_.valid()) {
        if (reading_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        take(reading_.get());
    }
    if (!again_ && seen_ == frame_.files_version && used_ == frame_.used) return;
    again_ = false;
    seen_ = frame_.files_version;
    used_ = frame_.used;
    reading_ = std::async(std::launch::async, [content = frame_.project->content(), folder = folder_, all = all_, used = used_, stop = &stop_] { return read(content, folder, all, used, stop); });
}

void GroundCovers::read_now() {
    if (!frame_.project) return;
    if (reading_.valid()) (void)reading_.get();
    seen_ = frame_.files_version;
    // Twice when pictures got their materials.
    for (int i = 0; i < 2; ++i) {
        again_ = false;
        take(read(frame_.project->content(), folder_, all_, used_, nullptr));
        if (!again_) break;
    }
}

void GroundCovers::set_all(const bool all) {
    if (all_ == all) return;
    all_ = all;
    again_ = true;
}

// ---- Pictures brought in ----------------------------------------------------

std::string GroundCovers::bring(const std::vector<fs::path>& files, const bool by_tool, std::string& error) {
    if (!frame_.project) {
        error = tr("No project is open.");
        return {};
    }
    const auto folder = frame_.project->ground();
    // Their names in the folder: one taken by another file gets a number.
    std::vector<FileToCopy> copies;
    std::vector<ImageItem> images;
    std::string first;
    std::error_code ec;
    const auto same = [](const fs::path& a, const fs::path& b) { return read_text(a) == read_text(b); };
    std::set<std::string> names;
    for (const auto& file : files) {
        const auto name = core::path_text(file.filename());
        const bool material = project::material_file(name);
        if (!material && !picture_file(file)) continue;
        if (!fs::is_regular_file(file, ec)) {
            error = trf("%s: no such file", name.c_str());
            return {};
        }
        const auto kind = material ? std::string(project::material_file_suffix) : core::path_text(file.extension());
        const auto stem = name.substr(0, name.size() - kind.size());
        auto to = name;
        for (int number = 2; names.contains(core::fold_case(to)) || (fs::exists(folder / core::utf8_path(to), ec) && !same(file, folder / core::utf8_path(to))); ++number)
            to = stem + " " + std::to_string(number) + kind;
        names.insert(core::fold_case(to));
        copies.push_back({.from = file, .to = to});
        if (material) {
            if (first.empty()) first = to;
        } else {
            images.push_back({.source = to});
        }
    }
    if (copies.empty()) {
        error = tr("A cover is a picture: PNG, JPG, TGA, BMP or ACE.");
        return {};
    }
    std::size_t covers = 0;
    for (const auto& image : images) {
        const auto set = map_set(image.source, images);
        if (another_map(image.source, set)) continue;
        const auto material = stem_of(image.source) + std::string(project::material_file_suffix);
        ++covers;
        if (first.empty()) first = material;
        if (fs::exists(folder / core::utf8_path(material), ec) || names.contains(core::fold_case(material))) continue;
        copies.push_back({.to = material, .text = material_text(image.source, set, material)});
    }
    const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto keep = frame_.project->root / "Library" / "Undo" / (std::to_string(stamp) + "-g" + std::to_string(++serial_));
    auto placed = put_files(copies, folder, keep, error);
    if (!placed) return {};
    std::vector<project::Source> changed;
    for (const auto& file : placed->files) changed.push_back(content_source(*frame_.project, file));
    if (!placed->files.empty()) {
        const auto name = std::string(by_tool ? "MCP: " : "") + (covers > 1 ? trf("Covers: %zu", covers) : trf("Cover: %s", stem_of(stem_of(first)).c_str()));
        const auto files_there = placed->files.size();
        const auto shared = std::make_shared<PlacedFiles>(std::move(*placed));
        const auto swap = [this, shared](const bool out) {
            std::string why;
            if (!(out ? take_out(*shared, why) : put_back(*shared, why))) news_ = why;
            again_ = true;
        };
        if (frame_.world) frame_.world->undo().push({.name = name, .undo = [swap] { swap(true); }, .redo = [swap] { swap(false); }, .bytes = files_there * 256});
        if (frame_.build) frame_.build(std::move(changed));
    } else {
        fs::remove_all(keep, ec);
    }
    first = folder_ + first;
    scroll_to_ = first;
    read_now();
    return first;
}

// ---- The window's -----------------------------------------------------------

ImTextureID GroundCovers::texture(const GroundCoverItem& item, const float side) {
    if (!frame_.bridge || item.picture.empty()) return ImTextureID{};
    const auto pixels = static_cast<std::uint32_t>(std::lround(std::clamp(side, 32.0f, 256.0f) / 32.0f)) * 32;
    return pictures_.get(*frame_.bridge, "cover:" + item.source + ":" + hex(item.key) + ":" + std::to_string(pixels), [file = item.picture, pixels] {
        const auto map = read_map(file);
        if (!map) return PictureMaker::Picture{};
        return PictureMaker::Picture{pixels, pixels, assets::image_thumbnail({.width = map.width, .height = map.height, .pixels = map.pixels->data()}, pixels)};
    });
}

void GroundCovers::draw_picture(const GroundCoverItem* item, const float side) {
    if (frame_.bridge) pictures_.poll(*frame_.bridge);
    const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + side, a.y + side};
    ImGui::Dummy({side, side});
    auto& draw = *ImGui::GetWindowDrawList();
    const float round = (std::max)(ImGui::GetStyle().FrameRounding, 4.0f);
    const auto shown = item ? texture(*item, side) : ImTextureID{};
    if (shown) draw.AddImageRounded(shown, a, b, {0, 0}, {1, 1}, IM_COL32_WHITE, round);
    else if (item) draw.AddRectFilled(a, b, ImGui::GetColorU32({item->colour[0], item->colour[1], item->colour[2], 1.0f}), round);
    else draw.AddRectFilled(a, b, ImGui::GetColorU32(ImGuiCol_FrameBg), round);
    draw.AddRect(a, b, ImGui::GetColorU32(ImGuiCol_Border), round);
}

bool GroundCovers::draw_tiles(const char* id, std::string& chosen, const float rows) {
    if (frame_.bridge) pictures_.poll(*frame_.bridge);
    // As high as they are, `rows` of them at most.
    const float least = TileView::least * look::scale();
    const float all = view_.tops.empty() ? least : view_.tops.back() + ImGui::GetStyle().WindowPadding.y * 2.0f;
    const float height = std::clamp(all, least, least * rows * 1.35f);
    view_.size = TileView::least;
    int scroll = -1;
    if (!scroll_to_.empty())
        for (std::size_t i = 0; i < items_.size(); ++i)
            if (core::fold_case(items_[i].source) == core::fold_case(scroll_to_)) scroll = static_cast<int>(i), scroll_to_.clear();
    const auto item_of = [&](const std::string& source) { return find(source); };
    const auto folded = core::fold_case(chosen);
    const auto events = editor::draw_tiles(
        view_, id, {0.0f, height}, static_cast<int>(items_.size()), project_, list_key_,
        [&](const int i) {
            const auto& item = items_[static_cast<std::size_t>(i)];
            AssetTile tile{.name = shown_name(item), .picture = item.source, .chosen = core::fold_case(item.source) == folded};
            if (!item.error.empty()) tile.note = tr("error"), tile.note_colour = look::colour::bad;
            return tile;
        },
        [&](const std::string& source) {
            const auto* item = item_of(source);
            const auto made = item ? texture(*item, least) : ImTextureID{};
            return Thumbnail{.state = made ? Thumbnail::State::ready : Thumbnail::State::failed, .texture = made};
        },
        scroll, {});
    if (events.clicked < 0 && events.opened < 0) return false;
    const auto& picked = items_[static_cast<std::size_t>(events.clicked >= 0 ? events.clicked : events.opened)].source;
    if (core::fold_case(picked) == folded) return false;
    chosen = picked;
    return true;
}

} // namespace openrts::editor
