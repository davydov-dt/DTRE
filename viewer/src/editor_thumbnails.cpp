// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "editor_thumbnails.hpp"

#include <algorithm>
#include <chrono>

#include <openrts/core/load_budget.hpp>
#include <openrts/assets/content_resolver.hpp>
#include <openrts/assets/material_preview.hpp>
#include <openrts/assets/model_import.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/assets/thumbnail.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/block_compression.hpp>
#include <openrts/formats/material.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/project/materials.hpp>
#include <openrts/renderer/model_assets.hpp>

#include "ui_text.hpp"

namespace openrts::viewer {

namespace {

bool is_model(const std::string& kind) { return assets::model_file(kind) != assets::ModelFile::none; }

// A built route's file (x.glb.orc) is shown by its source's name: the
// game finds the built one by that (assets::locate).
std::string without_orc(const std::string& path) {
    if (path.size() > 4 && core::fold_case(path.substr(path.size() - 4)) == ".orc") return path.substr(0, path.size() - 4);
    return path;
}

bool is_image(const std::string& kind) {
    return kind == ".ace" || kind == ".png" || kind == ".jpg" || kind == ".jpeg" || kind == ".tga" || kind == ".bmp" || kind == ".ktx2"
        || kind == ".dds";
}

// A material's own file (not a model's list of its parts').
bool is_material(const std::string& path) { return project::material_file(path) && project::material_model(path).empty(); }

// An image's level 0 as RGBA8 (decoded from its blocks when it kept none).
const std::vector<std::uint8_t>* level0(const formats::AceRgbaImage& image, std::vector<std::uint8_t>& decoded) {
    if (!image.pixels.empty()) return &image.pixels;
    if (!image.blocks.empty())
        decoded = formats::decode_blocks(image.block_format, image.width, image.height, image.blocks[0].data(), image.blocks[0].size());
    else if (!image.bc1.empty())
        decoded = formats::decode_blocks(formats::BlockFormat::bc1, image.width, image.height, image.bc1[0].data(), image.bc1[0].size());
    return decoded.empty() ? nullptr : &decoded;
}

// A model with its textures' texels: a route's from its TEXTURES, then
// GLOBAL's (a car's: beside it).
struct Drawn {
    renderer::StreamedModelAsset asset;
    std::vector<std::vector<std::uint8_t>> decoded;
    std::vector<assets::ThumbnailTexture> images;
};

Drawn with_pixels(Drawn drawn) {
    if (!drawn.asset.ok()) return drawn;
    drawn.decoded.resize(drawn.asset.model.images.size());
    drawn.images.resize(drawn.asset.model.images.size());
    for (std::size_t i = 0; i < drawn.images.size() && i < drawn.asset.textures.size(); ++i) {
        const auto& texture = drawn.asset.textures[i];
        if (!texture.image) continue;
        if (const auto* pixels = level0(*texture.image, drawn.decoded[i]))
            drawn.images[i] = {.width = texture.image->width, .height = texture.image->height, .pixels = pixels->data()};
    }
    return drawn;
}

Drawn load_drawn(const core::Vfs& vfs, const core::VirtualPath& file, const std::string& route_folder) {
    std::vector<core::VirtualPath> folders;
    if (!route_folder.empty())
        if (auto textures = core::VirtualPath::parse(route_folder + "/TEXTURES")) folders.push_back(std::move(*textures));
    if (auto global = core::VirtualPath::parse("GLOBAL/TEXTURES")) folders.push_back(std::move(*global));
    return with_pixels({.asset = renderer::load_model_asset(vfs, file, folders)});
}

} // namespace

EditorThumbnails::EditorThumbnails(WGPUDevice device) : device_(device) {}

EditorThumbnails::~EditorThumbnails() {
    for (auto& job : jobs_) job.made.wait();
    for (auto& [_, entry] : entries_) drop(entry);
}

bool EditorThumbnails::being_made(const std::string& path) const {
    return std::any_of(jobs_.begin(), jobs_.end(), [&](const Job& job) { return job.path == path; });
}

bool EditorThumbnails::pictured(const std::string& path) {
    const auto parsed = core::VirtualPath::parse(without_orc(path));
    if (!parsed) return false;
    const auto kind = core::fold_case(parsed->extension());
    return is_model(kind) || is_image(kind) || is_material(parsed->str());
}

void EditorThumbnails::drop(Entry& entry) {
    if (entry.view) wgpuTextureViewRelease(entry.view);
    entry.view = nullptr;
    entry.texture = {};
}

editor::Thumbnail EditorThumbnails::get(const std::string& path) {
    // Not among those kept: a folder shown as tiles asks for all of its files.
    if (!pictured(path)) return {.state = editor::Thumbnail::State::failed, .error = tr("no picture of this kind of file")};
    auto& entry = entries_[path];
    entry.asked = frame_;
    entry.shown.fresh = entry.generation == generation_;
    const bool wanted = entry.shown.state == editor::Thumbnail::State::waiting || !entry.shown.fresh;
    if (wanted && !entry.queued && !being_made(path)) entry.queued = true;
    return entry.shown;
}

editor::Thumbnail EditorThumbnails::get(const std::string& name, const std::function<editor::ThumbnailScene()>& scene) {
    if (!scene && !entries_.contains(name)) return {};
    auto& entry = entries_[name];
    entry.asked = frame_;
    entry.shown.fresh = entry.generation == generation_;
    const bool wanted = entry.shown.state == editor::Thumbnail::State::waiting || !entry.shown.fresh;
    if (!scene || !wanted || entry.queued || being_made(name)) return entry.shown;
    if (!entry.scene) entry.scene = std::make_shared<const editor::ThumbnailScene>(scene());
    entry.queued = !entry.scene->models.empty() || !entry.scene->lamps.empty();
    if (!entry.queued) {
        entry.generation = generation_;
        entry.shown = {.state = editor::Thumbnail::State::failed, .error = tr("nothing in it is drawn")};
    }
    return entry.shown;
}

EditorThumbnails::Made EditorThumbnails::make(const std::shared_ptr<const core::Vfs>& vfs, const editor::ThumbnailScene& scene) {
    Made made;
    const assets::ContentResolver resolver(vfs);
    // Each file read once, however many of it stand there.
    std::map<std::string, Drawn> loaded;
    std::vector<assets::ThumbnailModel> models;
    std::string missing;
    for (const auto& one : scene.models) {
        const auto name = one.figure ? "a figure " + std::to_string(one.figure->hash) : core::fold_case(one.file);
        auto it = loaded.find(name);
        if (it == loaded.end()) {
            it = loaded.try_emplace(name).first;
            if (one.figure) {
                if (const auto route = core::VirtualPath::parse("ROUTES/" + scene.route)) it->second = with_pixels({.asset = renderer::load_structure(*vfs, *route, *one.figure)});
            } else if (const auto found = resolver.resolve(assets::AssetKind::shape, one.file, {.route_name = scene.route}); found.found()) {
                it->second = load_drawn(*vfs, *found.resolved_path, "ROUTES/" + scene.route);
            }
            if (it->second.asset.model.draws.empty()) missing = one.file;
        }
        if (it->second.asset.model.draws.empty()) continue;
        auto& put = models.emplace_back();
        put.model = &it->second.asset.model;
        put.images = it->second.images;
        for (int row = 0; row < 4; ++row)
            for (int column = 0; column < 3; ++column) put.place[static_cast<std::size_t>(row * 3 + column)] = one.place[row][column];
    }
    std::vector<assets::ThumbnailLamp> lamps;
    for (const auto& lamp : scene.lamps)
        lamps.push_back({.position = {lamp.position.x, lamp.position.y, lamp.position.z}, .colour = {lamp.colour.x, lamp.colour.y, lamp.colour.z}});
    if (models.empty() && lamps.empty()) {
        made.error = missing.empty() ? tr("nothing in it is drawn") : trf("no model %s", missing.c_str());
        return made;
    }
    made.pixels = assets::models_thumbnail(models, lamps, size);
    made.png = formats::encode_png(size, size, made.pixels);
    return made;
}

EditorThumbnails::Made EditorThumbnails::make(const core::Vfs& vfs, const std::string& path) {
    Made made;
    const auto parsed = core::VirtualPath::parse(without_orc(path));
    if (!parsed) {
        made.error = "not a path";
        return made;
    }
    const auto kind = core::fold_case(parsed->extension());
    if (is_model(kind)) {
        const auto& text = parsed->str();
        std::string route_folder;
        if (core::fold_case(text.substr(0, 7)) == "routes/")
            if (const auto slash = text.find('/', 7); slash != std::string::npos) route_folder = text.substr(0, slash);
        const auto drawn = load_drawn(vfs, *parsed, route_folder);
        if (!drawn.asset.ok()) {
            made.error = drawn.asset.error.empty() ? drawn.asset.model.error : drawn.asset.error;
            return made;
        }
        made.pixels = assets::model_thumbnail(drawn.asset.model, drawn.images, size);
        made.png = formats::encode_png(size, size, made.pixels);
        return made;
    }
    if (is_material(parsed->str())) {
        // On a ball in a studio, its maps as the game finds them; a texture's
        // own on that texture.
        const auto text = vfs.read(*parsed);
        auto material = formats::parse_material(text ? *text : std::string(), parsed->str(), true);
        if (!text || !material.ok()) {
            made.error = text ? material.error : "cannot be read";
            return made;
        }
        if (!material.patch.base_color) {
            const auto name = std::string(parsed->filename());
            for (const char* image : {".ktx2", ".ace", ".png", ".jpg", ".tga", ".bmp"}) {
                auto file = name.substr(0, name.size() - project::material_file_suffix.size()) + image;
                if (const auto beside = parsed->parent().resolve(file); beside && assets::exists(vfs, *beside)) {
                    material.patch.base_color = formats::MaterialMap{.path = std::move(file), .from = parsed->str()};
                    break;
                }
            }
        }
        const auto preview = assets::preview_material(material.patch, [&](const formats::MaterialMap& map) {
            const auto file = parsed->parent().resolve(map.path);
            const auto image = file ? assets::load_texture_image(vfs, *file) : formats::AceDecodeResult{};
            std::vector<std::uint8_t> decoded;
            const auto* pixels = image.ok() ? level0(*image.image, decoded) : nullptr;
            return pixels ? assets::preview_map(image.image->width, image.image->height, *pixels) : assets::PreviewMap{};
        });
        made.pixels = assets::material_ball(preview, size);
        made.png = formats::encode_png(size, size, made.pixels);
        return made;
    }
    if (is_image(kind)) {
        const auto image = assets::load_texture_image(vfs, *parsed);
        if (!image.ok()) {
            made.error = image.error;
            return made;
        }
        std::vector<std::uint8_t> decoded;
        const auto* pixels = level0(*image.image, decoded);
        if (!pixels) {
            made.error = "no texels";
            return made;
        }
        made.pixels = assets::image_thumbnail({.width = image.image->width, .height = image.image->height, .pixels = pixels->data()}, size);
        made.png = formats::encode_png(size, size, made.pixels);
        return made;
    }
    made.error = "no picture of this kind of file";
    return made;
}

ImTextureID EditorThumbnails::picture(const std::string& key, const std::uint32_t width, const std::uint32_t height, const std::vector<std::uint8_t>& rgba) {
    if (const auto it = pictures_.find(key); it != pictures_.end()) {
        it->second.asked = frame_;
        return static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(it->second.view));
    }
    if (rgba.empty() || width == 0 || height == 0 || rgba.size() != std::size_t{width} * height * 4) return ImTextureID{};
    auto uploaded = renderer::upload_rgba8_texture(device_, {.width = width, .height = height, .pixels = &rgba}, "editor-picture");
    if (!uploaded.ok()) return ImTextureID{};
    auto& picture = pictures_[key];
    picture.texture = std::move(uploaded.texture);
    picture.view = wgpuTextureCreateView(picture.texture.get(), nullptr);
    picture.asked = frame_;
    return static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(picture.view));
}

void EditorThumbnails::poll(std::shared_ptr<const core::Vfs> vfs) {
    ++frame_;
    // The editor's pictures not asked for lately go (the map moved on), the
    // oldest first past kept_pictures.
    for (auto it = pictures_.begin(); it != pictures_.end();) {
        if (it->second.asked + 120 < frame_ || pictures_.size() > kept_pictures * 2) {
            if (it->second.view) wgpuTextureViewRelease(it->second.view);
            it = pictures_.erase(it);
        } else {
            ++it;
        }
    }
    // Another route's files: all of them go. The same with files changed (a
    // build's hot reload): each stays till it is made again (get()).
    if (vfs != vfs_) {
        for (auto& [_, entry] : entries_) drop(entry);
        entries_.clear();
        vfs_ = std::move(vfs);
    }
    generation_ = vfs_ ? vfs_->generation() : 0;
    // The finished ones onto the card.
    for (auto it = jobs_.begin(); it != jobs_.end();) {
        if (it->made.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            ++it;
            continue;
        }
        auto made = it->made.get();
        const auto job = std::move(*it);
        it = jobs_.erase(it);
        if (job.vfs != vfs_) continue; // of the route before
        auto& entry = entries_[job.path];
        drop(entry);
        entry.generation = job.generation;
        if (made.pixels.size() != std::size_t{size} * size * 4) {
            entry.shown = {.state = editor::Thumbnail::State::failed, .error = made.error};
            continue;
        }
        auto uploaded = renderer::upload_rgba8_texture(device_, {.width = size, .height = size, .pixels = &made.pixels}, "editor-thumbnail");
        if (!uploaded.ok()) {
            entry.shown = {.state = editor::Thumbnail::State::failed, .error = uploaded.error};
            continue;
        }
        entry.texture = std::move(uploaded.texture);
        entry.view = wgpuTextureCreateView(entry.texture.get(), nullptr);
        entry.shown = {.state = editor::Thumbnail::State::ready,
                       .texture = static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(entry.view)),
                       .png = std::make_shared<const std::string>(std::move(made.png)),
                       .size = size};
    }
    if (!vfs_) return;
    // The next ones: with nothing to show yet before those made again, the
    // asked for most lately before others; those not asked for in a second
    // given up (asked again, queued again).
    while (jobs_.size() < at_once) {
        const std::string* next = nullptr;
        std::pair<bool, std::uint64_t> best;
        for (auto& [path, entry] : entries_) {
            if (!entry.queued) continue;
            if (entry.asked + 60 < frame_) {
                entry.queued = false;
                continue;
            }
            const std::pair now{entry.shown.state == editor::Thumbnail::State::waiting, entry.asked};
            if (!next || now > best) {
                next = &path;
                best = now;
            }
        }
        if (!next) break;
        auto& entry = entries_[*next];
        entry.queued = false;
        jobs_.push_back({.path = *next, .vfs = vfs_, .generation = generation_, .made = std::async(std::launch::async, [vfs = vfs_, path = *next, scene = entry.scene] {
                             const core::LoadSlot load_slot;
                             return scene ? make(vfs, *scene) : make(*vfs, path);
                         })});
    }
    // At most `kept`: the longest not asked for go, never one in sight now
    // (those without a picture take the places of others, not of the card).
    if (entries_.size() > kept) {
        std::vector<std::pair<std::uint64_t, std::string>> by_age;
        for (const auto& [path, entry] : entries_)
            if (!being_made(path) && entry.asked + 1 < frame_) by_age.emplace_back(entry.asked, path);
        std::sort(by_age.begin(), by_age.end());
        for (std::size_t i = 0; i < by_age.size() && entries_.size() > kept; ++i) {
            auto it = entries_.find(by_age[i].second);
            drop(it->second);
            entries_.erase(it);
        }
    }
}

} // namespace openrts::viewer
