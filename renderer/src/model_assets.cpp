#include <openrts/renderer/model_assets.hpp>

#include <algorithm>
#include <cstdio>
#include <exception>
#include <map>
#include <memory>
#include <string>
#include <mutex>
#include <unordered_set>

#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/msts_shape_import.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/core/core.hpp>
#include <openrts/formats/cab_description.hpp>
#include <openrts/formats/shape_file.hpp>

#include "car_box_shape.hpp"
#include "cargo_shape.hpp"
#include "dynamic_track_shape.hpp"
#include "forest_shape.hpp"
#include "transfer_shape.hpp"

namespace openrts::renderer {
namespace {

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
    // A candidate is there as its file or built (`<file>.orc`, assets::locate).
    for (const auto& candidate : texture.candidates) {
        if (assets::exists(vfs, candidate)) {
            texture.source_path = candidate;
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
        decoded = std::make_shared<formats::AceDecodeResult>(assets::load_texture_image(vfs, *texture.source_path));
        if (cache) cache->emplace(texture.source_path->key(), decoded);
    }
    if (decoded->ok()) {
        texture.image = *decoded->image;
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
    return result;
}

// openRTS's cargo pile or stream (cargo_shape.hpp), loaded as a shape; its
// texture from the folder it names.
[[nodiscard]] StreamedModelAsset load_cargo_asset(const core::Vfs& vfs, const core::VirtualPath& path, TextureDecodeCache* cache,
                                                  const TextureVariant& variant) {
    StreamedModelAsset result{.source_path = path};
    auto cargo = build_cargo_shape(path);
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
    texture.image = std::move(box.image);
    result.textures.push_back(std::move(texture));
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
    return keys;
}

std::vector<std::string> alternative_texture_folders(const std::uint32_t flags, const TextureVariant& variant) {
    // rts1.exe 0x4224F8: the whole value, not its bits.
    const bool snowing = variant.weather == rts::Weather::snow;
    const auto season = variant.season;
    const bool snow = season == rts::Season::winter || (season != rts::Season::summer && snowing);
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
        return variant.night ? std::vector<std::string>{"NIGHT"} : std::vector<std::string>{};
    case 0x101: // night, else snow
        if (variant.night) return {"NIGHT"};
        return snow ? std::vector<std::string>{"SNOW"} : std::vector<std::string>{};
    default: // any other value: snow
        return snow ? std::vector<std::string>{"SNOW"} : std::vector<std::string>{};
    }
}

std::vector<std::string> texture_variant_key(const std::uint32_t flags, const TextureVariant& variant) {
    return alternative_texture_folders(flags, variant);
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
    if (shape.extension() == ".cargopile" || shape.extension() == ".cargostream") return load_cargo_asset(vfs, shape, cache, variant);
    if (shape.extension() == ".carbox") return load_car_box_asset(shape);
    StreamedModelAsset result{.source_path = shape};
    // An RTS .repaint (TSR's ChS2 and others: the .rtseng's WagonShape, a
    // cab's Cabin): Repaint ( Shape ( "x.s" ) ShapeDescription ( "x.sd" )
    // TextureReplace ( "old.ace" "new.ace" ) ... ), named relative to it.
    core::VirtualPath geometry = shape;
    core::VirtualPath description_file = shape.with_extension(".sd");
    formats::Repaint repaint;
    if (core::fold_case(shape.extension()) == ".repaint") {
        const auto text = vfs.read(shape);
        if (!text) {
            result.error = "cannot read the repaint";
            return result;
        }
        repaint = formats::parse_repaint(*text);
        const auto target = repaint.ok() ? shape.parent().resolve(repaint.shape) : std::nullopt;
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

    result.texture_key = texture_variant_key(result.model.description.alternative_texture, variant);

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
            auto texture = resolve_texture(vfs, wanted, std::move(candidates), folders, cache);
            texture.image_name = name;
            result.textures.push_back(std::move(texture));
            continue;
        }
        result.textures.push_back(resolve_texture(vfs, name, shape_texture_candidates(shape, name, texture_directories), folders, cache));
    }
    // openRTS's materials (PBR stage 4).
    load_model_materials(vfs, result, cache);
    return result;
}

} // namespace

} // namespace openrts::renderer
