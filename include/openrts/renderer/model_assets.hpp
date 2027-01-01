// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <openrts/assets/model.hpp>
#include <openrts/assets/mirror_faces.hpp>
#include <openrts/assets/tail_disc.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/ace_file.hpp>
#include <openrts/formats/material.hpp>
#include <openrts/formats/shape_binary.hpp>
#include <openrts/formats/shape_description.hpp>
#include <openrts/formats/shape_override.hpp>
#include <openrts/renderer/night_glow.hpp>
#include <openrts/renderer/rts_season.hpp>

namespace openrts::formats {
struct StructureShape;
}

namespace openrts::renderer {

// One image of a shape, resolved and decoded on a worker thread.
struct StreamedTextureAsset {
    std::string image_name; // as written in the shape
    std::optional<core::VirtualPath> source_path;
    // Every candidate looked at, so a texture that appears later (a new file,
    // a mod) is noticed by hot reload.
    std::vector<core::VirtualPath> candidates;
    // One for all the models loaded together that use the file: not changed
    // in place, a model that needs it otherwise takes a copy.
    std::shared_ptr<const formats::AceRgbaImage> image;
    std::string error;
};

// What the world looks like for ESD_Alternative_Texture: night, the season
// and the weather pick an image's subfolder (TEXTURES\NIGHT, \WINTER, ...).
struct TextureVariant {
    bool night = false;
    // The night's pictures laid over the day's (renderer/night_glow.hpp),
    // the experimental path's: a shape's images stay the day's (the snow's
    // in winter), its NIGHT ones come beside them (StreamedModelAsset::night).
    bool night_over_day = false;
    rts::Season season = rts::Season::summer;
    rts::Weather weather = rts::Weather::clear;
    bool operator==(const TextureVariant&) const = default;
};

// The subfolder a shape with this ESD_Alternative_Texture value takes its
// images from in this world (rts1.exe 0x4224F8, the whole value): 252 the
// season's (WINTERSNOW / WINTER / AUTUMNSNOW / AUTUMN / SPRINGSNOW / SPRING,
// none in summer); 256 NIGHT at night; 257 NIGHT at night, else SNOW; any
// other non-zero value SNOW. SNOW: in winter, or when it snows outside
// summer. An image missing there is taken from the folder itself (openRTS).
[[nodiscard]] std::vector<std::string> alternative_texture_folders(std::uint32_t flags, const TextureVariant& variant);
// What a model's textures depend on in this world: its folders.
// Whether a shape with this value has its NIGHT pictures laid over the day's
// (TextureVariant::night_over_day) in this world.
[[nodiscard]] bool night_over_day(std::uint32_t flags, const TextureVariant& variant);
[[nodiscard]] std::vector<std::string> texture_variant_key(std::uint32_t flags, const TextureVariant& variant);

// Shapes the world places as TrackObj (track and road sections) and the
// dynamic track's piece. RTS loads them as a kind of their own (rts1.exe
// 0x41B6D0), for which its .sd reader (0x4BB7BC) sets ESD_Alternative_Texture
// to 1 whatever the file says: their images come from SNOW in winter (the
// GLOBAL road shapes' .sd say 0, and Uspensk's roads are snowy in RTS).
// openRTS keeps one model per shape: a shape also placed as a Static takes
// its track look there too. mark_track_shape returns true when the shape was
// not marked before (a model loaded already is then to be loaded again).
bool mark_track_shape(const core::VirtualPath& shape);
[[nodiscard]] bool is_track_shape(const core::VirtualPath& shape);

// A map of openRTS's materials (PBR stage 4, docs/pbr-materials.md) as the
// GPU takes it: RGBA8 with its mip levels. ORM is always occlusion,
// roughness, metallic (repacked from the file's layout, single maps put in
// their channels); a normal map's green points up (a "down" one flipped).
enum class MaterialMapKind : std::uint8_t { base_color, orm, normal, emissive, height, snow, mask };
struct MaterialMapAsset {
    MaterialMapKind kind{};
    std::string key; // the files and how they were packed: the GPU cache's key
    std::shared_ptr<const formats::AceDecodeResult> image;
};

// A primitive state's material, and the layers over RTS's it came from (the
// inspector shows where each field came from).
struct PrimitiveMaterialAsset {
    formats::Material material;
    std::vector<std::pair<formats::MaterialLayer, formats::MaterialPatch>> layers;
    // Into StreamedModelAsset::material_maps; -1: none.
    std::int32_t base_color = -1, orm = -1, normal = -1, emissive = -1, height = -1, snow = -1, mask = -1;
};

// CPU-resident model assembled by a worker thread. Creating the RenderModel
// remains a render-thread operation because it owns WebGPU calls.
// StreamedModelAsset::load_rank from which a model is not needed to drive
// (scenery): below it the track, signals, posts, crossings, trains.
inline constexpr int first_scenery_rank = 64;

struct NightPicture {
    StreamedTextureAsset texture;
    NightGlow glow;
};

struct StreamedModelAsset {
    core::VirtualPath source_path;
    // openRTS's model (assets/model.hpp), with the .sd's data (its
    // ESD_Alternative_Texture bits, light sources, ESD_Pickup_Object) in its
    // `description` and the normal maps' tangents in its `tangents`.
    assets::Model model;
    std::vector<StreamedTextureAsset> textures;
    // At night, laid over the day's (TextureVariant::night_over_day), of a
    // shape with the night bit: by image its NIGHT picture (none: no
    // source_path) and what of it shines. Empty otherwise.
    std::vector<NightPicture> night;
    // The folders the alternative textures gave for the variant it was loaded with.
    std::vector<std::string> texture_folders;
    std::vector<std::string> texture_key; // texture_variant_key it was loaded with
    // Its place in the queues (RouteStreamer, ModelLibrary): lower first. A
    // route's model is ranked by the object that asked for it: track,
    // signals, speed posts and crossings before the rest, the nearer before
    // the farther (0..63 and 64..127, a band per 256 m). 0 for the rest
    // (trains, cargo): as needed as the track.
    int load_rank = 0;
    // A cab's or a car's room seen from inside (TrainView's cabs, drawn in
    // the cab's pass): its cut-outs' thin cuts kept open in the far levels
    // (formats::mip_cut_factors), worked out for it alone. Worked out for
    // every TRAINS/ shape it took 7 to 9 s of each 10 s making Kuban's 600
    // cars, on OpenGL in the frame (the FX's 0-5 fps, 2026-12-15).
    // ModelLibrary keeps it for the shape's reloads.
    bool cab_view = false;
    // Rolling stock (a shape in TRAINS/ with WHEELS* nodes): where it would
    // carry the shared tail disc (assets/tail_disc.hpp).
    assets::TailDiscPlaces tail_discs;
    // Its side mirrors, as found (assets/mirror_faces.hpp).
    std::vector<assets::MirrorFace> mirrors;
    // The light material each primitive state has in the shape itself,
    // before its `<shape>.openrts` (the inspector's override) changed some.
    std::vector<std::int32_t> original_light;
    // For an RTS .repaint (source_path): the shape and .sd it names.
    std::vector<core::VirtualPath> sources;
    // openRTS's materials (load_model_materials): per primitive state (empty:
    // RTS's for all), their maps, the material files and maps looked for (hot
    // reload), and what was wrong with them. The tangents of the vertices of
    // primitives with a normal map are the model's (Model::tangents).
    std::vector<PrimitiveMaterialAsset> materials;
    std::vector<MaterialMapAsset> material_maps;
    std::vector<core::VirtualPath> material_files;
    std::vector<std::string> material_messages;
    // Its materials' maps all built (all_material_maps() when loaded); else
    // the base colours' alone, the RTS path's: made with them it is made
    // again, from its files, once the experimental path is chosen.
    bool all_material_maps = true;
    std::string error;

    [[nodiscard]] bool ok() const noexcept { return error.empty() && model.ok(); }
    // Keys of every file the model depends on: the shape, its .sd, a
    // repaint's shape and .sd, and all texture candidates.
    [[nodiscard]] std::vector<std::string> dependency_keys() const;
};

// Decoded textures shared between the models of one load batch.
using TextureDecodeCache = std::unordered_map<std::string, std::shared_ptr<const formats::AceDecodeResult>>;

// The images load_model_asset() decoded lately are kept a while for the next
// models that use them (RecentImages, model_assets.cpp). Called each frame
// (ModelLibrary::update): lets them go once none was asked for in seconds.
void let_go_recent_images() noexcept;

// Where an image name of `shape` may live, in search order: the preferred
// folders (a route's TEXTURES: global track shapes keep their textures there),
// next to the shape, the shape's TEXTURES and its parent's TEXTURES
// (GLOBAL/SHAPES -> GLOBAL/TEXTURES). Names may use `\` and `..`.
[[nodiscard]] std::vector<core::VirtualPath> shape_texture_candidates(const core::VirtualPath& shape,
                                                                      std::string_view image_name,
                                                                      const std::vector<core::VirtualPath>& preferred);

// openRTS's override of a shape (formats/shape_override.hpp): the file
// beside it, `<shape file>.openrts`.
[[nodiscard]] core::VirtualPath shape_override_path(const core::VirtualPath& shape);
// The inspector's overrides held for this run: they win over the file (it
// is written to a mod that may only be mounted at the next start).
// std::nullopt drops the one held.
void hold_shape_override(const core::VirtualPath& shape, std::optional<formats::ShapeOverride> data);
// The override for `shape`: the one held, else its file, else none.
[[nodiscard]] formats::ShapeOverride find_shape_override(const core::Vfs& vfs, const core::VirtualPath& shape);

// openRTS's materials of a shape (formats/material.hpp): the file beside it,
// `<shape file>.material.json5`.
[[nodiscard]] core::VirtualPath shape_material_path(const core::VirtualPath& shape);
// The inspector's materials held for this run, as hold_shape_override.
void hold_shape_material(const core::VirtualPath& shape, std::optional<formats::ShapeMaterialFile> data);
// The shape's material entries: the inspector's held ones, else its file's
// (the last one read well when it now has an error), else none. `held`:
// whether they are the inspector's.
[[nodiscard]] formats::ShapeMaterialFile find_shape_material(const core::Vfs& vfs, const core::VirtualPath& shape, bool* held = nullptr);
// RTS's material of a primitive by its light material (renderer/pbr.hpp).
[[nodiscard]] formats::Material rts_material(std::int32_t light_material);
// MikkTSpace tangents (xyz and the bitangent's sign) of the vertices of
// `model`'s primitive states marked in `normal_mapped`, with the texture
// coordinates' v up (1 - v), as Blender and Substance Painter bake: the
// bitangent points up the image, as a normal map's green. A vertex whose
// corners need different tangents (a mirrored UV seam) is copied (`split`
// copies appended to model.vertices, the indices moved to them). Triangles
// without a texture area get none (`degenerate`); a vertex without one has 0.
struct MaterialTangents {
    std::vector<std::array<float, 4>> tangents; // per vertex, the copies' too; empty: none made
    std::size_t degenerate = 0;
    std::size_t split = 0;
    bool failed = false;
};
// `second_uv`: by material, its normal map on the second UV set (the
// tangents from Vertex::uv2; a model with one).
[[nodiscard]] MaterialTangents make_material_tangents(assets::Model& model, const std::vector<bool>& normal_mapped,
                                                      const std::vector<bool>& second_uv = {});

// The primitives' materials of `asset` (a shape's, loaded): RTS's, then the
// texture's file (and its night or season variant's), then the shape's
// entries; their maps decoded and repacked (through `cache`), the tangents
// for normal maps. Nothing when no file says anything.
void load_model_materials(const core::Vfs& vfs, StreamedModelAsset& asset, TextureDecodeCache* cache = nullptr);

// Which of the materials' maps the loaders build: all (the default, for
// the tools and the tests), or, once a ModelRenderer for the RTS path
// alone is made (rts_path_material_maps), the base colours' alone: the
// RTS path draws no other. Its relief, normal, ORM, glow and snow maps
// were decoded for every model all the same and waited with it: 7 GB of
// them on Uspensk's first load on two threads (2026-12-15). All again,
// for good, once the experimental path is chosen (all_material_maps_wanted).
// OPENRTS_MODEL_EXTRAS=always: all, as before (comparisons).
[[nodiscard]] bool all_material_maps() noexcept;
void rts_path_material_maps() noexcept;
void all_material_maps_wanted() noexcept;

// A ground texture's material (TERRTEX, docs/pbr-materials.md): the files
// by its name in MATERIALS, beside it in TERRTEX, then beside its season's
// variant, over the ground's own (Lambert, terrain_surface_material). Its
// normal and ORM maps as the GPU takes them (null: none, or they failed).
struct TerrainMaterialAsset {
    formats::Material material;
    bool found = false; // a material file was read
    std::shared_ptr<const formats::AceDecodeResult> normal, orm;
};
[[nodiscard]] TerrainMaterialAsset load_terrain_material(const core::Vfs& vfs, const core::VirtualPath& texture);

// Worker-thread job: parses the shape and decodes every texture it uses.
// `shape` may be an RTS .repaint: the Shape and ShapeDescription it names,
// with its TextureReplace images; the model keeps the repaint's path.
[[nodiscard]] StreamedModelAsset load_model_asset(const core::Vfs& vfs,
                                                  const core::VirtualPath& shape,
                                                  const std::vector<core::VirtualPath>& texture_directories,
                                                  TextureDecodeCache* cache = nullptr,
                                                  const TextureVariant& variant = {});
// The same of a structure not in the route's tiles (a figure of a prefab,
// for its picture): its materials from the route's folder.
[[nodiscard]] StreamedModelAsset load_structure(const core::Vfs& vfs, const core::VirtualPath& route, const formats::StructureShape& shape);

} // namespace openrts::renderer
