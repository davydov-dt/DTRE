#include "editor_thumbnails.hpp"

#include <algorithm>
#include <chrono>

#include <openrts/core/load_budget.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/assets/thumbnail.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/block_compression.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/renderer/model_assets.hpp>

#include "ui_text.hpp"

namespace openrts::viewer {

namespace {

bool is_model(const std::string& kind) {
    return kind == ".s" || kind == ".gltf" || kind == ".glb";
}

// A built route's file (x.glb.orc) is shown by its source's name: the
// game finds the built one by that (assets::locate).
std::string without_orc(const std::string& path) {
    if (path.size() > 4 && core::fold_case(path.substr(path.size() - 4)) == ".orc") return path.substr(0, path.size() - 4);
    return path;
}

bool is_image(const std::string& kind) {
    return kind == ".ace" || kind == ".png" || kind == ".jpg" || kind == ".jpeg" || kind == ".tga" || kind == ".bmp" || kind == ".dds";
}

// An image's level 0 as RGBA8 (decoded from its blocks when it kept none).
const std::vector<std::uint8_t>* level0(const formats::AceRgbaImage& image, std::vector<std::uint8_t>& decoded) {
    if (!image.pixels.empty()) return &image.pixels;
    if (!image.blocks.empty())
        decoded = formats::decode_blocks(image.block_format, image.width, image.height, image.blocks[0].data(), image.blocks[0].size());
    else if (!image.bc1.empty())
        decoded = formats::decode_blocks(formats::BlockFormat::bc1, image.width, image.height, image.bc1[0].data(), image.bc1[0].size());
    return decoded.empty() ? nullptr : &decoded;
}

} // namespace

EditorThumbnails::EditorThumbnails(WGPUDevice device) : device_(device) {}

EditorThumbnails::~EditorThumbnails() {
    if (job_.valid()) job_.wait();
    for (auto& [_, entry] : entries_) drop(entry);
}

bool EditorThumbnails::pictured(const std::string& path) {
    const auto parsed = core::VirtualPath::parse(without_orc(path));
    if (!parsed) return false;
    const auto kind = core::fold_case(parsed->extension());
    return is_model(kind) || is_image(kind);
}

void EditorThumbnails::drop(Entry& entry) {
    if (entry.view) wgpuTextureViewRelease(entry.view);
    entry.view = nullptr;
    entry.texture = {};
}

editor::Thumbnail EditorThumbnails::get(const std::string& path) {
    auto& entry = entries_[path];
    entry.asked = frame_;
    if (entry.shown.state == editor::Thumbnail::State::waiting && !entry.queued && job_path_ != path) {
        if (!pictured(path)) {
            entry.shown = {.state = editor::Thumbnail::State::failed, .error = tr("no picture of this kind of file")};
        } else {
            entry.queued = true;
        }
    }
    return entry.shown;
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
        // A route's model: its TEXTURES, then GLOBAL's (a car's: beside it).
        std::vector<core::VirtualPath> folders;
        const auto& text = parsed->str();
        if (core::fold_case(text.substr(0, 7)) == "routes/") {
            if (const auto slash = text.find('/', 7); slash != std::string::npos)
                if (auto textures = core::VirtualPath::parse(text.substr(0, slash) + "/TEXTURES")) folders.push_back(std::move(*textures));
        }
        if (auto global = core::VirtualPath::parse("GLOBAL/TEXTURES")) folders.push_back(std::move(*global));
        const auto asset = renderer::load_model_asset(vfs, *parsed, folders);
        if (!asset.ok()) {
            made.error = asset.error.empty() ? asset.model.error : asset.error;
            return made;
        }
        std::vector<std::vector<std::uint8_t>> decoded(asset.model.images.size());
        std::vector<assets::ThumbnailTexture> images(asset.model.images.size());
        for (std::size_t i = 0; i < images.size() && i < asset.textures.size(); ++i) {
            const auto& texture = asset.textures[i];
            if (!texture.image) continue;
            if (const auto* pixels = level0(*texture.image, decoded[i]))
                images[i] = {.width = texture.image->width, .height = texture.image->height, .pixels = pixels->data()};
        }
        made.pixels = assets::model_thumbnail(asset.model, images, size);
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
    // Other files (a route opened, a build's hot reload): made again.
    const auto generation = vfs ? vfs->generation() : 0;
    if (vfs != vfs_ || generation != generation_) {
        if (job_.valid()) job_.wait();
        job_ = {};
        job_path_.clear();
        for (auto& [_, entry] : entries_) drop(entry);
        entries_.clear();
        vfs_ = std::move(vfs);
        generation_ = generation;
    }
    if (!vfs_) return;
    // A finished one onto the card.
    if (job_.valid() && job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto made = job_.get();
        auto& entry = entries_[job_path_];
        job_path_.clear();
        if (made.pixels.size() == std::size_t{size} * size * 4) {
            auto uploaded = renderer::upload_rgba8_texture(device_, {.width = size, .height = size, .pixels = &made.pixels}, "editor-thumbnail");
            if (uploaded.ok()) {
                drop(entry);
                entry.texture = std::move(uploaded.texture);
                entry.view = wgpuTextureCreateView(entry.texture.get(), nullptr);
                entry.shown = {.state = editor::Thumbnail::State::ready,
                               .texture = static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(entry.view)),
                               .png = std::make_shared<const std::string>(std::move(made.png)),
                               .size = size};
            } else {
                entry.shown = {.state = editor::Thumbnail::State::failed, .error = uploaded.error};
            }
        } else {
            entry.shown = {.state = editor::Thumbnail::State::failed, .error = made.error};
        }
    }
    // The next: the one asked for most lately; those not asked for in a
    // second given up (asked again, queued again).
    if (!job_.valid()) {
        std::string next;
        std::uint64_t latest = 0;
        for (auto& [path, entry] : entries_) {
            if (!entry.queued) continue;
            if (entry.asked + 60 < frame_) {
                entry.queued = false;
                continue;
            }
            if (next.empty() || entry.asked > latest) {
                next = path;
                latest = entry.asked;
            }
        }
        if (!next.empty()) {
            entries_[next].queued = false;
            job_path_ = next;
            job_ = std::async(std::launch::async, [vfs = vfs_, next] { const core::LoadSlot load_slot; return make(*vfs, next); });
        }
    }
    // At most `kept`: the longest not asked for go.
    if (entries_.size() > kept) {
        std::vector<std::pair<std::uint64_t, std::string>> by_age;
        for (const auto& [path, entry] : entries_)
            if (path != job_path_) by_age.emplace_back(entry.asked, path);
        std::sort(by_age.begin(), by_age.end());
        for (std::size_t i = 0; i < by_age.size() && entries_.size() > kept; ++i) {
            auto it = entries_.find(by_age[i].second);
            drop(it->second);
            entries_.erase(it);
        }
    }
}

} // namespace openrts::viewer
