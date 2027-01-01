// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/renderer/model_assets.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <exception>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#include <openrts/assets/block_model.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/route_pickups.hpp>
#include <openrts/assets/msts_shape_import.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/core/core.hpp>
#include <openrts/formats/cab_description.hpp>
#include <openrts/formats/shape_file.hpp>

#include "car_box_shape.hpp"
#include "cargo_shape.hpp"
#include "catenary_shape.hpp"
#include "structure_shape.hpp"
#include "structure_surfaces.hpp"
#include "dynamic_track_shape.hpp"
#include "forest_shape.hpp"
#include "person_shape.hpp"
#include "transfer_shape.hpp"

namespace openrts::renderer {
namespace {

// The images decoded lately, one for all the loading threads. A route's
// models use the same textures over and over, and each model read and
// decoded its own: 2895 images, 9 GB of texels, out of 747 files for the nine
// tiles around a station of Novokuznetsk (2026-12-25). A model now takes the
// image another one still holds (waiting to be made), else one of the last
// `kept_limit` bytes of them; no two threads decode one file at once.
class RecentImages {
public:
    using Image = std::shared_ptr<const formats::AceDecodeResult>;

    [[nodiscard]] Image get(const core::Vfs& vfs, const core::VirtualPath& path) {
        const auto key = key_of(vfs, path);
        std::vector<Image> gone; // freed after the lock
        std::unique_lock lock(mutex_);
        for (;;) {
            const auto it = entries_.find(key);
            if (it == entries_.end()) break;
            if (auto image = it->second.image.lock()) {
                keep(it->second, image, gone);
                return image;
            }
            if (!it->second.decoding) break;
            decoded_.wait(lock);
        }
        entries_[key].decoding = true;
        lock.unlock();
        Image image;
        try {
            image = std::make_shared<const formats::AceDecodeResult>(assets::load_texture_image(vfs, path));
        } catch (...) {
            lock.lock();
            entries_.erase(key);
            decoded_.notify_all();
            throw;
        }
        lock.lock();
        auto& entry = entries_[key];
        entry.decoding = false;
        entry.image = image;
        keep(entry, image, gone);
        decoded_.notify_all();
        return image;
    }

    void let_go_idle() {
        if (kept_bytes_.load(std::memory_order_relaxed) == 0) return;
        std::vector<Image> gone;
        {
            const std::unique_lock lock(mutex_, std::try_to_lock);
            if (!lock || std::chrono::steady_clock::now() - asked_ < idle) return;
            for (auto& [_, entry] : entries_)
                if (entry.kept) gone.push_back(std::move(entry.kept));
            kept_bytes_ = 0;
            std::erase_if(entries_, [](const auto& each) { return !each.second.decoding && each.second.image.expired(); });
        }
        // Not in the frame: giving back 128 MB takes milliseconds.
        freeing_ = std::async(std::launch::async, [gone = std::move(gone)]() mutable { gone.clear(); });
    }

private:
    static constexpr std::size_t kept_limit = std::size_t{128} << 20;
    static constexpr std::chrono::seconds idle{3};

    struct Entry {
        std::weak_ptr<const formats::AceDecodeResult> image; // while anyone holds it
        Image kept;
        std::size_t bytes = 0;
        std::uint64_t asked = 0; // the turn it was asked for last
        bool decoding = false;
    };

    // The file really read, in this state of the files (as dynamic_track_piece's).
    [[nodiscard]] static std::string key_of(const core::Vfs& vfs, const core::VirtualPath& path) {
        std::string key = std::to_string(vfs.generation()) + "|" + path.key();
        if (const auto origin = vfs.origin(assets::locate(vfs, path)))
            key += "|" + core::path_text(origin->location) + "|" + origin->member;
        return key;
    }

    void keep(Entry& entry, const Image& image, std::vector<Image>& gone) {
        asked_ = std::chrono::steady_clock::now();
        entry.asked = ++turn_;
        if (entry.kept) return;
        entry.kept = image;
        entry.bytes = 0;
        if (image->image) {
            entry.bytes = image->image->pixels.size();
            for (const auto* levels : {&image->image->mips, &image->image->bc1, &image->image->blocks})
                for (const auto& level : *levels) entry.bytes += level.size();
        }
        kept_bytes_ += entry.bytes;
        // Over the limit: the ones asked for longest ago let go.
        while (kept_bytes_ > kept_limit) {
            Entry* oldest = nullptr;
            for (auto& [_, each] : entries_)
                if (each.kept && &each != &entry && (!oldest || each.asked < oldest->asked)) oldest = &each;
            if (!oldest) break;
            kept_bytes_ -= oldest->bytes;
            gone.push_back(std::move(oldest->kept));
        }
    }

    std::mutex mutex_;
    std::condition_variable decoded_;
    std::unordered_map<std::string, Entry> entries_;
    std::atomic<std::size_t> kept_bytes_{0};
    std::uint64_t turn_ = 0;
    std::chrono::steady_clock::time_point asked_{};
    std::future<void> freeing_;
};

RecentImages& recent_images() {
    static RecentImages images;
    return images;
}

// One image: the first of `candidates` that exists, with the alternative
// folders (`folders`) tried first inside each candidate's folder; decoded
// through `cache` when given.
[[nodiscard]] StreamedTextureAsset resolve_texture(const core::Vfs& vfs, std::string name, std::vector<core::VirtualPath> candidates,
                                                   const std::vector<std::string>& folders, TextureDecodeCache* cache) {
    StreamedTextureAsset texture{.image_name = std::move(name)};
    texture.candidates = std::move(candidates);
    if (!folders.empty()) {
        // The alternative folders first, inside each folder the image may be in.
        std::vector<core::VirtualPath> alternatives;
        for (const auto& folder : folders) {
            for (const auto& candidate : texture.candidates) {
                const auto sub = candidate.parent().resolve(std::string_view(folder));
                const auto file = sub ? sub->resolve(candidate.filename()) : std::nullopt;
                if (file && std::find(alternatives.begin(), alternatives.end(), *file) == alternatives.end()) alternatives.push_back(*file);
            }
        }
        texture.candidates.insert(texture.candidates.begin(), alternatives.begin(), alternatives.end());
    }
    // A candidate is there as its file or built (`<file>.orc`, assets::locate),
    // or as a `.ktx2` (or other modern image) beside its legacy name.
    for (const auto& candidate : texture.candidates) {
        if (const auto resolved = assets::resolve_texture_path(vfs, candidate)) {
            texture.source_path = *resolved;
            break;
        }
    }
    if (!texture.source_path) {
        texture.error = "Texture unresolved: " + texture.image_name;
        return texture;
    }
    std::shared_ptr<const formats::AceDecodeResult> decoded;
    if (cache) {
        if (const auto it = cache->find(texture.source_path->key()); it != cache->end()) decoded = it->second;
    }
    if (!decoded) {
        // openRTS's texture (assets/texture.hpp): built, or imported from the file.
        decoded = cache ? std::make_shared<const formats::AceDecodeResult>(assets::load_texture_image(vfs, *texture.source_path))
                        : recent_images().get(vfs, *texture.source_path);
        if (cache) cache->emplace(texture.source_path->key(), decoded);
    }
    if (decoded->ok()) {
        texture.image = std::shared_ptr<const formats::AceRgbaImage>(decoded, &*decoded->image);
    } else {
        texture.error = decoded->error;
    }
    return texture;
}

// A model openRTS makes (a transfer, forest, cargo pile, car box) as its own:
// through the shape importer, named for what made it.
[[nodiscard]] assets::Model procedural_model(const formats::ShapeModel& shape, const char* importer) {
    auto model = assets::import_msts_shape(shape);
    model.origin.importer = importer;
    return model;
}

// A transfer (transfer_shape.hpp), loaded as a shape. Its texture comes from
// the route's TEXTURES, from SNOW when it snows (rts1.exe 0x41B6D0 builds its
// path with 0x4224F8 and the value 1).
[[nodiscard]] StreamedModelAsset load_transfer_asset(const core::Vfs& vfs, const core::VirtualPath& path, TextureDecodeCache* cache,
                                                     const TextureVariant& variant) {
    StreamedModelAsset result{.source_path = path};
    auto transfer = build_transfer_shape(vfs, path);
    if (!transfer.error.empty()) {
        result.error = transfer.error;
        return result;
    }
    result.model = procedural_model(transfer.model, "transfer");
    result.model.description.alternative_texture = 1;
    result.texture_folders = alternative_texture_folders(result.model.description.alternative_texture, variant);
    result.texture_key = texture_variant_key(result.model.description.alternative_texture, variant);
    std::vector<core::VirtualPath> candidates;
    if (transfer.texture_folder) {
        if (auto file = transfer.texture_folder->resolve(transfer.texture)) candidates.push_back(std::move(*file));
    }
    result.textures.push_back(resolve_texture(vfs, transfer.texture, std::move(candidates), result.texture_folders, cache));
    // An open store's name may stand for no picture: its ground stays the terrain.
    if (!result.textures.back().source_path && assets::store_cargo(transfer.texture)) result.model.draws.clear();
    return result;
}

// openRTS's cargo pile or stream (cargo_shape.hpp), loaded as a shape; its
// texture from the folder it names.
[[nodiscard]] StreamedModelAsset load_cargo_asset(const core::Vfs& vfs, const core::VirtualPath& path, TextureDecodeCache* cache,
                                                  const TextureVariant& variant) {
    StreamedModelAsset result{.source_path = path};
    auto cargo = path.extension() == ".storeheap" ? build_store_heap(vfs, path) : build_cargo_shape(path);
    if (!cargo.error.empty()) {
        result.error = cargo.error;
        return result;
    }
    result.model = procedural_model(cargo.model, "cargo");
    result.texture_folders = alternative_texture_folders(0, variant);
    result.texture_key = texture_variant_key(0, variant);
    std::vector<core::VirtualPath> candidates;
    if (cargo.texture) candidates.push_back(*cargo.texture);
    result.textures.push_back(resolve_texture(vfs, result.model.images.front(), std::move(candidates), {}, cache));
    return result;
}

// The stand-in box of a car whose files are not here (car_box_shape.hpp),
// loaded as a shape; its texture made with it.
[[nodiscard]] StreamedModelAsset load_car_box_asset(const core::VirtualPath& path) {
    StreamedModelAsset result{.source_path = path};
    auto box = build_car_box_shape(path);
    if (!box.error.empty()) {
        result.error = box.error;
        return result;
    }
    result.model = procedural_model(box.model, "car_box");
    StreamedTextureAsset texture{.image_name = "openrts-car-box"};
    texture.source_path = core::VirtualPath::parse("TRAINS/TRAINSET/openrts-car-box.ace");
    texture.image = std::make_shared<const formats::AceRgbaImage>(std::move(box.image));
    result.textures.push_back(std::move(texture));
    return result;
}

// A person (person_shape.hpp), loaded as a shape: a picture a level, with the
// bones that hold it. Cloth for the experimental path, no snow on it.
[[nodiscard]] StreamedModelAsset load_person_asset(const core::Vfs& vfs, const core::VirtualPath& path) {
    StreamedModelAsset result{.source_path = path};
    auto built = build_person_model(vfs, path);
    if (!built.error.empty()) {
        result.error = built.error;
        return result;
    }
    result.model = procedural_model(built.model, "person");
    if (built.rig && result.model.vertices.size() == built.influences.size()) {
        result.model.rig = std::move(built.rig);
        result.model.influences = std::move(built.influences);
        for (auto& draw : result.model.draws) draw.node = -1; // the bones place it
    }
    for (std::size_t i = 0; i < built.images.size(); ++i) {
        StreamedTextureAsset texture{.image_name = result.model.images[i]};
        texture.source_path = core::VirtualPath::parse("GLOBAL/TEXTURES/" + result.model.images[i] + ".ace");
        texture.image = std::move(built.images[i]);
        result.textures.push_back(std::move(texture));
    }
    result.model.material_patches.resize(result.model.materials.size());
    for (auto& patch : result.model.material_patches) patch.roughness = 0.82f;
    load_model_materials(vfs, result);
    return result;
}

// openRTS's own contact line (catenary_shape.hpp), loaded as a shape; its
// textures made with it. Its materials for the experimental path: the wires
// and tubes throw no shadow (thinner than the shadow maps' texels).
[[nodiscard]] StreamedModelAsset load_catenary_asset(const core::Vfs& vfs, const core::VirtualPath& path) {
    StreamedModelAsset result{.source_path = path};
    const auto object = find_catenary(vfs, path);
    result.sources = {object.world_file};
    auto built = object.shape ? build_catenary_model(*object.shape) : CatenaryModel{};
    result.error = !object.error.empty() ? object.error : built.error;
    if (!result.error.empty()) {
        std::fprintf(stderr, "contact line %s: %s\n", path.str().c_str(), result.error.c_str());
        return result;
    }
    result.model = procedural_model(built.model, catenary_importer);
    for (std::size_t i = 0; i < built.images.size(); ++i) {
        StreamedTextureAsset texture{.image_name = result.model.images[i]};
        texture.source_path = core::VirtualPath::parse("GLOBAL/TEXTURES/" + result.model.images[i] + ".ace");
        texture.image = std::make_shared<const formats::AceRgbaImage>(std::move(built.images[i]));
        result.textures.push_back(std::move(texture));
    }
    auto& patches = result.model.material_patches;
    patches.resize(result.model.materials.size());
    const auto look = [&](const CatenaryMaterial material, const float roughness, const formats::ShadowMode shadow) {
        auto& patch = patches[static_cast<std::size_t>(material)];
        patch.roughness = roughness;
        patch.shadow_mode = shadow;
    };
    look(CatenaryMaterial::metal, 0.6f, formats::ShadowMode::none);
    look(CatenaryMaterial::insulator, 0.25f, formats::ShadowMode::automatic);
    look(CatenaryMaterial::concrete, 0.95f, formats::ShadowMode::automatic);
    load_model_materials(vfs, result);
    return result;
}

// openRTS's own road, platform or fence (structure_shape.hpp), loaded as a
// shape: its surfaces are made here too; one with a material of the
// project's own takes it as a model does. In winter the RTS path has its
// pictures under snow, the experimental one the material's snow.
[[nodiscard]] StreamedModelAsset structure_asset(const core::Vfs& vfs, const core::VirtualPath& path, const core::VirtualPath& route, const formats::StructureShape& shape,
                                                 const TextureVariant& variant) {
    StreamedModelAsset result{.source_path = path};
    auto built = build_structure_model(shape);
    result.error = built.error;
    if (!result.error.empty()) {
        std::fprintf(stderr, "structure %s: %s\n", path.str().c_str(), result.error.c_str());
        return result;
    }
    result.model = procedural_model(built.model, structure_importer);
    // A block is a model like any other: no season's pictures of its own.
    const bool block = shape.block;
    const std::uint32_t alternative = block ? 0u : 1u;
    result.model.second_uv = !block;
    result.model.description.alternative_texture = alternative;
    result.texture_folders = alternative_texture_folders(alternative, variant);
    result.texture_key = texture_variant_key(alternative, variant);
    const bool snowy = !result.texture_folders.empty() && !all_material_maps();
    auto& patches = result.model.material_patches;
    patches.resize(result.model.materials.size());
    std::vector<core::VirtualPath> materials;
    for (std::size_t i = 0; i < built.primitives.size() && i < patches.size(); ++i) {
        const auto& primitive = built.primitives[i];
        StreamedTextureAsset texture{.image_name = result.model.images[i]};
        auto picture = block ? SurfacePicture{"openrts-block", assets::plain_block_picture()} : surface_colour(primitive.stuff, snowy);
        auto& patch = patches[i];
        patch = block ? assets::plain_block_material() : surface_material(primitive.stuff);
        if (primitive.material && primitive.material <= shape.materials.size() && !shape.materials[primitive.material - 1u].file.empty()) {
            const auto file = route.resolve(shape.materials[primitive.material - 1u].file);
            const auto text = file ? vfs.read(*file) : std::nullopt;
            if (file) materials.push_back(*file);
            if (auto own = text ? formats::parse_material(*text, file->str(), true) : formats::MaterialFile{}; text && own.ok()) {
                patch = formats::whole_material(std::move(own.patch));
                if (patch.base_color && patch.base_color->path.empty()) {
                    // No picture: its colour alone (a block's with its alpha, as the build has it).
                    const auto colour = patch.base_color_factor.value_or(std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f});
                    const auto alpha = static_cast<std::uint8_t>(std::lround(std::clamp(block ? colour[3] : 1.0f, 0.0f, 1.0f) * 255.0f));
                    formats::AceRgbaImage plain;
                    plain.width = plain.height = 4;
                    for (int t = 0; t < 16; ++t) {
                        for (const float c : {colour[0], colour[1], colour[2]})
                            plain.pixels.push_back(static_cast<std::uint8_t>(std::lround(std::pow(std::clamp(c, 0.0f, 1.0f), 1.0f / 2.2f) * 255.0f)));
                        plain.pixels.push_back(alpha);
                    }
                    picture = {"openrts-colour-" + std::to_string(plain.pixels[0]) + "-" + std::to_string(plain.pixels[1]) + "-" + std::to_string(plain.pixels[2]) +
                                   (alpha == 255 ? std::string() : "-" + std::to_string(alpha)),
                               std::make_shared<const formats::AceRgbaImage>(std::move(plain))};
                    patch.base_color.reset();
                    patch.base_color_factor.reset();
                }
            } else {
                std::fprintf(stderr, "structure %s: the material %s is not found or not read; its own look instead\n", path.str().c_str(),
                             shape.materials[primitive.material - 1u].file.c_str());
            }
        }
        if (block) assets::draw_by_alpha(result.model.materials[i], patch);
        else patch.shadow_mode = formats::ShadowMode::none;
        texture.source_path = core::VirtualPath::parse("GLOBAL/TEXTURES/" + picture.name + ".ace");
        texture.image = std::move(picture.image);
        result.textures.push_back(std::move(texture));
    }
    load_model_materials(vfs, result);
    result.material_files.insert(result.material_files.end(), materials.begin(), materials.end());
    return result;
}

[[nodiscard]] StreamedModelAsset load_structure_asset(const core::Vfs& vfs, const core::VirtualPath& path, const TextureVariant& variant) {
    const auto object = find_structure(vfs, path);
    StreamedModelAsset result{.source_path = path, .error = object.error};
    if (object.shape) result = structure_asset(vfs, path, object.world_file.parent().parent(), *object.shape, variant);
    else std::fprintf(stderr, "structure %s: %s\n", path.str().c_str(), result.error.c_str());
    result.sources = {object.world_file};
    return result;
}

// A forest (forest_shape.hpp), loaded as a shape. Its tree texture comes
// from the route's TEXTURES (else GLOBAL\TEXTURES), from the season's
// folder (rts1.exe 0x41B6D0 builds its path with 0x4224F8 and 252).
[[nodiscard]] StreamedModelAsset load_forest_asset(const core::Vfs& vfs, const core::VirtualPath& path, TextureDecodeCache* cache,
                                                   const TextureVariant& variant) {
    StreamedModelAsset result{.source_path = path};
    auto forest = build_forest_shape(vfs, path);
    if (!forest.error.empty()) {
        result.error = forest.error;
        return result;
    }
    result.model = procedural_model(forest.model, "forest");
    result.model.description.alternative_texture = 252;
    result.texture_folders = alternative_texture_folders(result.model.description.alternative_texture, variant);
    result.texture_key = texture_variant_key(result.model.description.alternative_texture, variant);
    std::vector<core::VirtualPath> candidates;
    if (forest.route_textures) {
        if (auto file = forest.route_textures->resolve(forest.texture)) candidates.push_back(std::move(*file));
    }
    if (const auto global = core::VirtualPath::parse("GLOBAL/TEXTURES")) {
        if (auto file = global->resolve(forest.texture)) candidates.push_back(std::move(*file));
    }
    result.textures.push_back(resolve_texture(vfs, forest.texture, std::move(candidates), result.texture_folders, cache));
    return result;
}

} // namespace

void let_go_recent_images() noexcept {
    try {
        recent_images().let_go_idle();
    } catch (...) {
        // No thread to free them on: freed here.
    }
}

core::VirtualPath shape_override_path(const core::VirtualPath& shape) {
    return core::VirtualPath::parse(shape.str() + ".openrts").value_or(shape);
}

namespace {

struct HeldOverrides {
    std::mutex mutex;
    std::map<std::string, formats::ShapeOverride> by_shape; // by shape key
};

HeldOverrides& held_overrides() {
    static HeldOverrides held;
    return held;
}

} // namespace

void hold_shape_override(const core::VirtualPath& shape, std::optional<formats::ShapeOverride> data) {
    auto& held = held_overrides();
    const std::lock_guard lock(held.mutex);
    if (data) {
        held.by_shape[shape.key()] = std::move(*data);
    } else {
        held.by_shape.erase(shape.key());
    }
}

formats::ShapeOverride find_shape_override(const core::Vfs& vfs, const core::VirtualPath& shape) {
    {
        auto& held = held_overrides();
        const std::lock_guard lock(held.mutex);
        if (const auto it = held.by_shape.find(shape.key()); it != held.by_shape.end()) return it->second;
    }
    const auto file = shape_override_path(shape);
    if (!assets::exists(vfs, file)) return {};
    if (const auto text = vfs.read(file)) return formats::parse_shape_override(*text);
    return {};
}

std::vector<std::string> StreamedModelAsset::dependency_keys() const {
    std::vector<std::string> keys{source_path.key(), source_path.with_extension(".sd").key(), shape_override_path(source_path).key()};
    for (const auto& source : sources) keys.push_back(source.key());
    keys.push_back(shape_material_path(source_path).key());
    for (const auto& file : material_files) keys.push_back(file.key());
    for (const auto& texture : textures) {
        for (const auto& candidate : texture.candidates) keys.push_back(candidate.key());
    }
    for (const auto& each : night) {
        for (const auto& candidate : each.texture.candidates) keys.push_back(candidate.key());
    }
    return keys;
}

std::vector<std::string> alternative_texture_folders(const std::uint32_t flags, const TextureVariant& variant) {
    // rts1.exe 0x4224F8: the whole value, not its bits.
    const bool snowing = variant.weather == rts::Weather::snow;
    const auto season = variant.season;
    const bool snow = season == rts::Season::winter || (season != rts::Season::summer && snowing);
    const bool night = variant.night && !variant.night_over_day;
    switch (flags) {
    case 0:
        return {};
    case 0xFC: // the six season folders
        switch (season) {
        case rts::Season::winter: return {snowing ? "WINTERSNOW" : "WINTER"};
        case rts::Season::autumn: return {snowing ? "AUTUMNSNOW" : "AUTUMN"};
        case rts::Season::spring: return {snowing ? "SPRINGSNOW" : "SPRING"};
        case rts::Season::summer: return {};
        }
        return {};
    case 0x100: // night
        return night ? std::vector<std::string>{"NIGHT"} : std::vector<std::string>{};
    case 0x101: // night, else snow
        if (night) return {"NIGHT"};
        return snow ? std::vector<std::string>{"SNOW"} : std::vector<std::string>{};
    default: // any other value: snow
        return snow ? std::vector<std::string>{"SNOW"} : std::vector<std::string>{};
    }
}

bool night_over_day(const std::uint32_t flags, const TextureVariant& variant) {
    return variant.night && variant.night_over_day && (flags == 0x100 || flags == 0x101);
}

std::vector<std::string> texture_variant_key(const std::uint32_t flags, const TextureVariant& variant) {
    auto key = alternative_texture_folders(flags, variant);
    if (night_over_day(flags, variant)) key.emplace_back("NIGHT over the day's");
    return key;
}

namespace {

struct TrackShapes {
    std::mutex mutex;
    std::unordered_set<std::string> keys;
};

TrackShapes& track_shapes() {
    static TrackShapes shapes;
    return shapes;
}

} // namespace

bool mark_track_shape(const core::VirtualPath& shape) {
    auto& shapes = track_shapes();
    const std::lock_guard lock(shapes.mutex);
    return shapes.keys.insert(shape.key()).second;
}

bool is_track_shape(const core::VirtualPath& shape) {
    auto& shapes = track_shapes();
    const std::lock_guard lock(shapes.mutex);
    return shapes.keys.contains(shape.key());
}

std::vector<core::VirtualPath> shape_texture_candidates(const core::VirtualPath& shape,
                                                        const std::string_view image_name,
                                                        const std::vector<core::VirtualPath>& preferred) {
    std::vector<core::VirtualPath> result;
    const auto add = [&](const std::optional<core::VirtualPath>& path) {
        if (path && std::find(result.begin(), result.end(), *path) == result.end()) result.push_back(*path);
    };
    for (const auto& directory : preferred) add(directory.resolve(image_name));
    const auto directory = shape.parent();
    add(directory.resolve(image_name));
    if (const auto textures = directory.resolve(std::string_view("TEXTURES"))) add(textures->resolve(image_name));
    if (const auto textures = directory.parent().resolve(std::string_view("TEXTURES"))) add(textures->resolve(image_name));
    return result;
}

namespace {

// A dynamic track (dynamic_track_shape.hpp): RTS's piece of track
// (GLOBAL/SHAPES/dyntrack.s, its textures and .sd as any shape's) bent along
// the object's sections.
// The dynamic track's piece with its textures, read once a set of files, a
// route's texture folders and a texture variant: every Dyntrack of a route
// bends the same piece, and reading its textures again for each (50 ms for
// dyntrack.s's three) kept a route of thousands of them (Kyiv-Poltava
// converted from ZDS: 10513) waiting for its track, a piece showing a minute
// late. A changed file (hot reload: a new VFS generation) reads it again.
[[nodiscard]] std::shared_ptr<const StreamedModelAsset> dynamic_track_piece(const core::Vfs& vfs, const core::VirtualPath& piece,
                                                                            const std::vector<core::VirtualPath>& texture_directories,
                                                                            TextureDecodeCache* cache, const TextureVariant& variant) {
    static std::mutex mutex;
    static std::map<std::string, std::shared_ptr<const StreamedModelAsset>> pieces;
    std::string key = std::to_string(vfs.generation()) + "|" + piece.key() + "|" + (variant.night ? "n" : "d") + "|" +
                      std::to_string(static_cast<int>(variant.season)) + "|" + std::to_string(static_cast<int>(variant.weather));
    if (const auto origin = vfs.origin(piece)) key += "|" + core::path_text(origin->location) + "|" + origin->member;
    for (const auto& folder : texture_directories) key += "|" + folder.key();
    const std::lock_guard lock(mutex);
    if (const auto it = pieces.find(key); it != pieces.end()) return it->second;
    // Other generations', variants' and routes' pieces: a few at most.
    if (pieces.size() >= 8) pieces.clear();
    auto loaded = std::make_shared<const StreamedModelAsset>(load_model_asset(vfs, piece, texture_directories, cache, variant));
    // A piece that failed is read again next time (it may come with a mod).
    if (loaded->ok()) pieces.emplace(std::move(key), loaded);
    return loaded;
}

[[nodiscard]] StreamedModelAsset load_dynamic_track_asset(const core::Vfs& vfs, const core::VirtualPath& path,
                                                          const std::vector<core::VirtualPath>& texture_directories, TextureDecodeCache* cache,
                                                          const TextureVariant& variant) {
    const auto object = find_dynamic_track(vfs, path);
    if (!object.error.empty()) {
        StreamedModelAsset failed{.source_path = path};
        failed.error = object.error;
        std::fprintf(stderr, "dynamic track %s: %s\n", path.str().c_str(), object.error.c_str());
        return failed;
    }
    const auto piece = dynamic_track_template();
    // RTS loads the piece as a track shape too (0x41B6D0): SNOW in winter.
    mark_track_shape(piece);
    auto result = *dynamic_track_piece(vfs, piece, texture_directories, cache, variant);
    result.source_path = path;
    result.sources = {piece, piece.with_extension(".sd"), object.world_file};
    if (!result.error.empty()) {
        result.error = "the dynamic track's piece " + piece.str() + ": " + result.error;
        std::fprintf(stderr, "dynamic track %s: %s\n", path.str().c_str(), result.error.c_str());
        return result;
    }
    // The piece's ESD_Dyntrack, read with its .sd into its description.
    float length = 20.0f, subdivision = 5.0f;
    if (result.model.description.dyntrack_length > 0.0f) length = result.model.description.dyntrack_length;
    if (result.model.description.dyntrack_subdivision > 0.0f) subdivision = result.model.description.dyntrack_subdivision;
    result.model = object.curve ? bend_track_curve(result.model, *object.curve, length, subdivision)
                                : bend_dynamic_track(result.model, object.sections, length, subdivision);
    if (!result.model.error.empty()) result.error = result.model.error;
    // Said in the log: a track that is not drawn is not something to guess at.
    if (!result.error.empty()) std::fprintf(stderr, "dynamic track %s: %s\n", path.str().c_str(), result.error.c_str());
    // Per vertex of the piece: not the bent model's.
    result.model.tangents.clear();
    result.model.description.lights.clear();
    result.model.description.pickup.reset();
    return result;
}

StreamedModelAsset load_model_asset_unguarded(const core::Vfs& vfs,
                                              const core::VirtualPath& shape,
                                              const std::vector<core::VirtualPath>& texture_directories,
                                              TextureDecodeCache* cache,
                                              const TextureVariant& variant);

} // namespace

StreamedModelAsset load_structure(const core::Vfs& vfs, const core::VirtualPath& route, const formats::StructureShape& shape) {
    return structure_asset(vfs, route, route, shape, {});
}

// Loaders run on workers and their futures' get() rethrows on the main
// thread: a throw (no memory, a filesystem error, a parser's) is the
// model's error, not the game's end (testers 2026-12-05: a crash while a
// network game loaded, an exception rethrown by a future).
StreamedModelAsset load_model_asset(const core::Vfs& vfs,
                                    const core::VirtualPath& shape,
                                    const std::vector<core::VirtualPath>& texture_directories,
                                    TextureDecodeCache* cache,
                                    const TextureVariant& variant) {
    try {
        return load_model_asset_unguarded(vfs, shape, texture_directories, cache, variant);
    } catch (const std::exception& e) {
        return StreamedModelAsset{.source_path = shape, .error = std::string("exception: ") + e.what()};
    } catch (...) {
        return StreamedModelAsset{.source_path = shape, .error = "exception"};
    }
}

namespace {

StreamedModelAsset load_model_asset_unguarded(const core::Vfs& vfs,
                                              const core::VirtualPath& shape,
                                              const std::vector<core::VirtualPath>& texture_directories,
                                              TextureDecodeCache* cache,
                                              const TextureVariant& variant) {
    if (shape.extension() == ".transfer") return load_transfer_asset(vfs, shape, cache, variant);
    if (shape.extension() == ".dyntrack") return load_dynamic_track_asset(vfs, shape, texture_directories, cache, variant);
    if (shape.extension() == ".forest") return load_forest_asset(vfs, shape, cache, variant);
    if (shape.extension() == ".cargopile" || shape.extension() == ".cargostream" || shape.extension() == ".storeheap") return load_cargo_asset(vfs, shape, cache, variant);
    if (shape.extension() == ".carbox") return load_car_box_asset(shape);
    if (shape.extension() == ".person") return load_person_asset(vfs, shape);
    if (shape.extension() == ".catenary") return load_catenary_asset(vfs, shape);
    if (shape.extension() == ".structure") return load_structure_asset(vfs, shape, variant);
    StreamedModelAsset result{.source_path = shape};
    // An RTS .repaint (TSR's ChS2 and others: the .rtseng's WagonShape, a
    // cab's Cabin): Repaint ( Shape ( "x.s" ) ShapeDescription ( "x.sd" )
    // TextureReplace ( "old.ace" "new.ace" ) ... ), named relative to it.
    core::VirtualPath geometry = shape;
    core::VirtualPath description_file = shape.with_extension(".sd");
    formats::Repaint repaint;
    if (core::fold_case(shape.extension()) == ".repaint") {
        repaint = formats::load_repaint(vfs, shape);
        if (!repaint.ok()) {
            result.error = "cannot read the repaint";
            return result;
        }
        const auto target = shape.parent().resolve(repaint.shape);
        if (!target) {
            result.error = "a repaint without a Shape";
            return result;
        }
        geometry = *target;
        description_file = geometry.with_extension(".sd");
        if (!repaint.description.empty()) {
            if (const auto named = shape.parent().resolve(repaint.description)) description_file = *named;
        }
        result.sources = {geometry, description_file};
    }
    if (const auto replacement = assets::model_replacement(vfs, geometry)) result.sources.push_back(*replacement);
    assets::ModelDescription about;
    if (const auto description = formats::load_shape_description(vfs, description_file); description.ok()) {
        about.alternative_texture = description.value->alternative_texture;
        about.lights = description.value->lights;
        about.pickup = description.value->pickup;
        about.dyntrack_length = description.value->dyntrack_length;
        about.dyntrack_subdivision = description.value->dyntrack_subdivision;
    }
    // A TrackObj's shape: SNOW in winter, whatever its .sd says (0x4BB7BC).
    if (is_track_shape(shape)) about.alternative_texture = 1;
    // openRTS's own changes to it (the inspector's, from a mod): NightTextures
    // ( 0 ) drops the night from its alternative textures (256 none, 257 the
    // snow alone), so every key made of them agrees.
    const auto own = find_shape_override(vfs, shape);
    if (own.lights) about.lights = *own.lights; // the inspector's lamps over the .sd's
    // A pickup's rates of openRTS's own over its ESD_Pickup_Object (its
    // whole rate, its points' own: docs/cargo.md, "Several points").
    if (own.pickup && about.pickup) {
        if (own.pickup->total_speed) about.pickup->total_speed = *own.pickup->total_speed;
        if (!own.pickup->point_speeds.empty()) about.pickup->point_speeds = own.pickup->point_speeds;
    }
    if (own.night_textures && !*own.night_textures) {
        if (about.alternative_texture == 0x100) about.alternative_texture = 0;
        else if (about.alternative_texture == 0x101) about.alternative_texture = 1;
    }
    result.texture_folders = alternative_texture_folders(about.alternative_texture, variant);

    // The geometry as openRTS's model: built, cached or imported (assets/model_loader.hpp).
    auto loaded = assets::load_msts_shape(vfs, geometry);
    result.model = std::move(loaded.model);
    if (!result.model.ok()) {
        result.error = result.model.error;
        return result;
    }
    result.model.description = std::move(about);
    result.original_light = assets::apply_override(result.model, own);
    if (!result.model.wheels.empty() && shape.key().starts_with("trains/")) {
        result.tail_discs = assets::tail_disc_places(result.model);
        result.mirrors = assets::mirror_faces(result.model);
        assets::part_mirrors(result.model, result.mirrors);
    }

    result.texture_key = texture_variant_key(result.model.description.alternative_texture, variant);

    // The images' NIGHT pictures beside the day's.
    const bool over_day = night_over_day(result.model.description.alternative_texture, variant);
    const auto add_night = [&](const std::string& name, const std::string& file, const std::vector<core::VirtualPath>& candidates) {
        if (!over_day) return;
        NightPicture night;
        std::vector<core::VirtualPath> files;
        for (const auto& candidate : candidates) {
            const auto folder = candidate.parent().resolve(std::string_view("NIGHT"));
            if (auto at = folder ? folder->resolve(candidate.filename()) : std::nullopt) files.push_back(std::move(*at));
        }
        // None there: the day's alone (its candidates kept for the hot reload).
        if (std::any_of(files.begin(), files.end(), [&](const auto& at) { return assets::exists(vfs, at); })) {
            night.texture = resolve_texture(vfs, file, std::move(files), {}, cache);
            night.texture.image_name = name;
            const auto& day = result.textures.back().image;
            if (day && night.texture.image) night.glow = night_glow(*day, *night.texture.image);
        } else {
            night.texture.image_name = name;
            night.texture.candidates = std::move(files);
        }
        result.night.push_back(std::move(night));
    };
    result.textures.reserve(result.model.images.size());
    for (std::size_t index = 0; index < result.model.images.size(); ++index) {
        const auto& name = result.model.images[index];
        const auto& folders = result.texture_folders;
        if (repaint.ok()) {
            // A replaced image: its new file beside the repaint, then beside
            // the shape; the others as the shape has them.
            const auto file_name = [](const std::string& path) {
                const auto slash = path.find_last_of("/\\");
                return core::fold_case(slash == std::string::npos ? path : path.substr(slash + 1));
            };
            const auto swap = std::find_if(repaint.textures.begin(), repaint.textures.end(),
                                           [&](const auto& pair) { return file_name(pair.first) == file_name(name); });
            // RTS 0x4BCCFC: the new file is the repaint's folder followed by
            // the text, so a leading slash ("/CabBCHEPT/CAB1KE_BCH.ace", the
            // VL80s and 2TE10 cabs) is still a folder beside the repaint.
            std::string wanted = name;
            if (swap != repaint.textures.end()) {
                const auto start = swap->second.find_first_not_of("/\\");
                if (start != std::string::npos) wanted = swap->second.substr(start);
            }
            auto candidates = swap != repaint.textures.end() ? shape_texture_candidates(shape, wanted, texture_directories)
                                                             : std::vector<core::VirtualPath>{};
            for (auto& candidate : shape_texture_candidates(geometry, wanted, texture_directories)) {
                if (std::find(candidates.begin(), candidates.end(), candidate) == candidates.end()) candidates.push_back(std::move(candidate));
            }
            auto texture = resolve_texture(vfs, wanted, candidates, folders, cache);
            texture.image_name = name;
            result.textures.push_back(std::move(texture));
            add_night(name, wanted, candidates);
            continue;
        }
        const auto candidates = shape_texture_candidates(shape, name, texture_directories);
        result.textures.push_back(resolve_texture(vfs, name, candidates, folders, cache));
        add_night(name, name, candidates);
    }
    // openRTS's materials (PBR stage 4).
    load_model_materials(vfs, result, cache);
    return result;
}

} // namespace

} // namespace openrts::renderer
