// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's own materials (PBR stage 4, docs/pbr-materials.md): what a
// surface is for the light beyond what RTS's data says. JSON5 files
// (core/json5.hpp) in the VFS, so mods and packs add them without touching
// the originals:
//
//  - beside a texture, for every model drawing it: `body.ace` ->
//    `body.material.json5`, format "openrts-material/1";
//  - beside a shape, for some of its primitives: `<shape file>.material.json5`
//    (`loco.s.material.json5`), format "openrts-shape-material/1", entries
//    selecting primitives by name, image and node, or index and image;
//  - in a map editor's project, anywhere: a shared material
//    (`Materials/steel.material.json5`, "openrts-material/1"), which the
//    entries of any model name (`material: "../Materials/steel.material.json5"`).
//    The project's build writes its fields out into them: the game knows only
//    the two above.
//
// A primitive's material is RTS's (its light material, renderer/pbr.hpp),
// then the texture's file, then the shape's entries, then the inspector's
// changes not saved yet, merged field by field (MaterialPatch: every field
// optional). The parameters are glTF's (metallic-roughness,
// KHR_materials_specular, KHR_materials_emissive_strength).

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::formats {

struct ShapeModel;

// How a packed map holds ambient occlusion, roughness and metallic:
//  - orm: R occlusion, G roughness, B metallic (glTF, Blender, Substance's
//    "glTF PBR Metal Roughness"; openRTS's own);
//  - mrao: R metallic, G roughness, B occlusion;
//  - hdrp_mask: Unity HDRP's mask, R metallic, G occlusion, B detail mask,
//    A smoothness (roughness = 1 - smoothness).
// Whatever the file's, it is repacked to ORM when loaded.
enum class OrmLayout : std::uint8_t { orm, mrao, hdrp_mask };
// A normal map's green: up (OpenGL, glTF, Blender) or down (DirectX,
// Unreal; flipped when loaded).
enum class NormalY : std::uint8_t { up, down };
enum class AlphaMode : std::uint8_t { opaque, mask, blend };
// How a surface takes part in the shadows by rays (docs/pbr-materials.md):
// auto as its alpha_mode, else as RTS's data has it (shadow_caster); opaque
// always a caster; mask its texture's alpha over alpha_cutoff; transmission
// lets light by, tinted by shadow_transmission where its texture is opaque
// (glass); none never.
enum class ShadowMode : std::uint8_t { automatic, opaque, mask, transmission, none };

[[nodiscard]] const char* layout_name(OrmLayout layout) noexcept;
[[nodiscard]] const char* normal_y_name(NormalY y) noexcept;

// A map a material file names: as written, and the file that named it (its
// folder resolves the path), and the UV set it is read by: 0 the first (the
// shape's texture's), 1 the second (`{ texture: "...", uv: 1 }`; a shape's
// `vertex_uvs ( 2 ... )`, glTF's TEXCOORD_1; the first where a model has
// none). The base colour is always read by the first.
struct MaterialMap {
    std::string path; // as written, '/' or '\'; empty (base_color: null, a shared material's): no picture, the colour alone
    std::string from; // the material file's virtual path
    std::uint8_t uv = 0;
    bool operator==(const MaterialMap&) const = default;
};

// A layer laid over the surface where one channel of the material's `mask`
// says (openRTS; pbr-materials.md "Mask layers"): rust, dust, oil, moss, worn
// paint, as the artist paints them. Its weight is the channel (0..1, read
// as stored, no gamma) times `strength`, at most 1; where it lies it brings
// its colour (mixed in, or multiplied for a tint or dirt), its roughness and
// its metallic, each only when given. Up to four, laid in order.
enum class MaskChannel : std::uint8_t { r, g, b, a };
enum class LayerBlend : std::uint8_t { mix, multiply };
inline constexpr std::size_t max_mask_layers = 4;
struct MaskLayer {
    std::string name; // for the inspector and, later, the mods (a layer's strength set from Luau)
    MaskChannel channel = MaskChannel::r;
    std::optional<std::array<float, 3>> colour; // linear, as base_color_factor
    LayerBlend blend = LayerBlend::mix;
    std::optional<float> roughness; // 0..1
    std::optional<float> metallic;  // 0..1
    float strength = 1.0f;          // 0..4
    bool operator==(const MaskLayer&) const = default;
};

// Some of a material's fields; the ones not set come from the layer below.
struct MaterialPatch {
    std::optional<std::array<float, 4>> base_color_factor; // times the texture, linear
    std::optional<MaterialMap> base_color;                 // instead of the shape's own texture
    std::optional<MaterialMap> orm;                        // packed occlusion, roughness, metallic
    std::optional<OrmLayout> layout;                       // orm's; with a new `orm` alone: orm
    std::optional<MaterialMap> ao_map, roughness_map, metallic_map; // one each (their red), over orm's channel
    std::optional<float> roughness;   // perceptual, 0..1; times the map's
    std::optional<float> metallic;    // 0..1; times the map's
    std::optional<float> reflectance; // a dielectric's F0, 0..0.16 (0.04: IOR 1.5)
    std::optional<float> specular;    // KHR_materials_specular's factor, 0..1
    std::optional<float> ao_strength; // 0..1: how much the map's occlusion darkens
    std::optional<MaterialMap> normal;
    std::optional<NormalY> normal_y;  // normal's; with a new `normal` alone: up
    std::optional<float> normal_strength; // 0..2
    std::optional<MaterialMap> emissive;
    std::optional<std::array<float, 3>> emissive_factor; // linear
    std::optional<float> emissive_strength;              // 0..100
    std::optional<MaterialMap> height;    // relief: white the surface, black `height_scale` under it (parallax)
    std::optional<float> height_scale;    // the relief's depth, m (0..0.1)
    std::optional<float> height_reference; // the map's level the model's surface lies at (0..1; 1 white)
    // Snow lying on the model (openRTS): the colour of the snow, its alpha
    // where it lies; shown as the winter or a snowfall has it, unseen in summer.
    std::optional<MaterialMap> snow;
    // The mask (each channel a layer's weight) and the layers over it; a new
    // `layers` replaces the ones below as a whole.
    std::optional<MaterialMap> mask;
    std::optional<std::vector<MaskLayer>> layers;
    std::optional<AlphaMode> alpha_mode;  // how its alpha is drawn (drawn_alpha), its depth, the ray shadows
    std::optional<float> alpha_cutoff;    // a cut-out's alpha a texel passes over (the drawing, its depth, the rays)
    std::optional<ShadowMode> shadow_mode;
    std::optional<std::array<float, 3>> shadow_transmission; // transmission's light let by, 0..1 each
    std::optional<bool> double_sided;     // read, not applied yet
    std::optional<bool> wet;              // false: never wet; true: wet as any surface, though it reflects nothing (foliage)

    [[nodiscard]] bool empty() const noexcept;
    // `over`'s fields over these. A new map without its partner resets it to
    // the default (orm without layout: orm; normal without normal_y: up), so
    // the partner of another map is never carried over; a new `orm` drops the
    // single maps below it. Numbers never drop a map.
    void merge(const MaterialPatch& over);
    bool operator==(const MaterialPatch&) const = default;
};

// Where a field of a primitive's material came from.
enum class MaterialLayer : std::uint8_t { rts, texture, texture_variant, shape, inspector, model };
[[nodiscard]] const char* layer_name(MaterialLayer layer) noexcept;

// A primitive's material, every field set.
struct Material {
    std::array<float, 4> base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
    std::optional<MaterialMap> base_color;
    std::optional<MaterialMap> orm;
    OrmLayout layout = OrmLayout::orm;
    std::optional<MaterialMap> ao_map, roughness_map, metallic_map;
    float roughness = 1.0f;
    float metallic = 0.0f;
    float reflectance = 0.04f;
    float specular = 1.0f;
    float ao_strength = 1.0f;
    std::optional<MaterialMap> normal;
    NormalY normal_y = NormalY::up;
    float normal_strength = 1.0f;
    std::optional<MaterialMap> emissive;
    std::array<float, 3> emissive_factor{0.0f, 0.0f, 0.0f};
    float emissive_strength = 1.0f;
    std::optional<MaterialMap> height;
    float height_scale = 0.01f;
    float height_reference = 1.0f;
    std::optional<MaterialMap> snow;
    std::optional<MaterialMap> mask;
    std::vector<MaskLayer> layers; // drawn only with a mask
    std::optional<bool> wet; // none: by its surface
    std::optional<AlphaMode> alpha_mode;
    std::optional<float> alpha_cutoff;
    ShadowMode shadow_mode = ShadowMode::automatic;
    std::array<float, 3> shadow_transmission{0.8f, 0.8f, 0.8f};

    [[nodiscard]] bool packed_maps() const noexcept { return orm || ao_map || roughness_map || metallic_map; }
    bool operator==(const Material&) const = default;
};

// `rts` (every field as RTS's data makes it) with the layers over it, in
// order. A layer bringing a roughness or metallic map makes the number a
// factor on it, as glTF has it: where the number is still RTS's, it becomes
// 1 (and RTS's specular factor 1: the map says how the surface shines); an
// emissive map with no factor set anywhere takes 1.
[[nodiscard]] Material resolve_material(const Material& rts, std::span<const MaterialPatch> layers);

// How the experimental renderer draws a primitive's alpha, its depth and its
// shadows: `rts` (its data's own: the blend shaders cut out or blended, the
// rest solid; whether it writes depth), or as its material's alpha_mode has
// it: opaque solid, its texture's alpha not read; mask cut out at its cut-off
// (alpha_cutoff, RTS's 0.3 without one); blend over what is behind it. Solid
// and cut out it writes depth, whatever the shape says; blended, as the shape
// says. RTS's own renderer keeps `rts`.
struct DrawnAlpha {
    bool alpha_test = false;
    bool blend = false;
    bool depth_write = true;
    bool operator==(const DrawnAlpha&) const = default;
};
[[nodiscard]] DrawnAlpha drawn_alpha(const Material* own, const DrawnAlpha& rts) noexcept;

// How a primitive casts the shadows by rays. RTS's surfaces (no alpha_mode,
// shadow_mode auto): an alpha-tested one a mask over RTS's reference (its
// GL_GREATER 0.3), a blended one (BlendATexDiff with depth) a mask over 0.9
// (its nearly opaque part: a car's body round its glass), and either none
// when its texture never reaches 0.9 (`max_alpha`, 0..255: glass, a lamp's
// shade, a shadow drawn under a car, testers 2026-11-27); the rest solid.
// alpha_cutoff the material's when given (the drawing's too).
// shadow_mode transmission: a layer letting light by, times
// mix(1, transmission, its texture's alpha) (formats-side, the rays have it).
struct ShadowCaster {
    enum class Kind : std::uint8_t { solid, mask, transmission, none } kind = Kind::solid;
    float cutoff = 0.5f; // a texel casts with its alpha over it
    std::array<float, 3> transmission{1.0f, 1.0f, 1.0f};
};
[[nodiscard]] ShadowCaster shadow_caster(const Material* own, bool alpha_test, bool blended, std::uint8_t max_alpha);
// The cut-off as an 8-bit alpha: a texel passes with its alpha over it (as
// GL_GREATER: 0.3 lets 77 / 255 by, not 76).
[[nodiscard]] std::uint8_t cutoff_byte(float cutoff) noexcept;
[[nodiscard]] constexpr bool alpha_passes(std::uint8_t alpha, std::uint8_t cutoff) noexcept { return alpha > cutoff; }

// How much of a cut-out's own surface its texture keeps (texels over
// `cutoff`, alpha_passes): 10 points inside each triangle (more on one
// stretched over many texels, a point every 4 or so, 528 at most), the UVs
// wrapped as the sampler repeats them, the triangles' mean.
// `uvs`: 6 a triangle (u, v of each corner); `rgba`: width x height texels
// of 4 bytes. 1 without a triangle or a texture.
[[nodiscard]] float kept_inside(std::span<const float> uvs, std::uint32_t width, std::uint32_t height,
                                std::span<const std::uint8_t> rgba, std::uint8_t cutoff);
// Whether a triangle's texture lets the view through anywhere on it: a
// texel not over `cutoff` (alpha_passes) at one of kept_inside's points.
// `uv`: its corners' u, v (6). true without a texture or a triangle
// (nothing known).
[[nodiscard]] bool shows_through(std::span<const float> uv, std::uint32_t width, std::uint32_t height,
                                 std::span<const std::uint8_t> rgba, std::uint8_t cutoff);
// A cut-out's alpha lowered in its far mipmap levels (1 to 8) so that as
// much of its own surface stays cut away as at the full size: thin cuts in
// an opaque texture (the symbols and frames cut out of a cab's key caps over
// their backlight, two or three texels wide) average to an alpha over the
// cut-off a level or two down, and the caps closed over the light, lit only
// in bits (the ЭП20's МСУД and БЛОК keys, testers 2026-12-09). Every texel
// under the triangles counted (sixteen times the texture's at most, else
// none lowered), a level's texels over those; a
// level whose texels passing grew by less than 5 % of those cut away at the
// full size is left as it is (the filtering's noise). The renderer asks it
// for trains' mostly opaque cut-outs (more kept than cut away) and lowers
// them in the cab only: thin opaque parts on a clear texture (foliage,
// rails' heads) grow in the far levels too, and keep their far raise
// (model/interface.wgsl). `mips`: levels 1.. (level k max(1, width >> k) x
// max(1, height >> k) texels of 4 bytes, AceRgbaImage::mips). Each
// level's factor as a byte (factor x 255, 64 at least), 255: not lowered.
[[nodiscard]] std::array<std::uint8_t, 8> mip_cut_factors(std::span<const float> uvs, std::uint32_t width, std::uint32_t height,
                                                          std::span<const std::uint8_t> rgba,
                                                          std::span<const std::vector<std::uint8_t>> mips, std::uint8_t cutoff);
// A cut-out keeping at least this much (kept_inside) takes the scene's
// light as an opaque surface does: the sky seen by rays and the light
// thrown back. Kuban (2026-12-09): trees, bushes, grass and lattice masts
// keep 0.05 to 0.68 of their surface, rails 0.48 to 0.74 (when lit, their thin
// heads went white in dashes under the lamps: too thin for the rays'
// normals from depth), a ВЛ80с's bogie 0.81 to 0.90, sleepers 0.96 to 0.99,
// buses and houses mostly 0.85 to 1. Foliage stays out: a tree's crossed
// cards hide the sky from each other, its crown went near black.
inline constexpr float cut_out_lit_as_solid = 0.78f;

// A material file (`body.material.json5`, "openrts-material/1").
struct MaterialFile {
    MaterialPatch patch;
    std::vector<std::string> warnings; // unknown keys, values out of range or of the wrong type (left out)
    std::string error;                 // the file is not taken
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};
// `file`: its virtual path, for the maps' `from` and the messages. `shared`:
// a project's shared material, whose base_color may be null (no picture).
[[nodiscard]] MaterialFile parse_material(std::string_view text, std::string_view file, bool shared = false);

// A shared material as it lies on a part, every number said: what its file
// leaves out is not the part's own but a plain matt surface (roughness 1,
// or its map's; metallic 0, or its map's; the reflection whole). Its picture
// left out (no base_color): the part keeps its own.
[[nodiscard]] MaterialPatch whole_material(MaterialPatch patch);

// The fields as a file has them: the key and its value's JSON5, in the
// documents' order.
[[nodiscard]] std::vector<std::pair<std::string, std::string>> material_fields(const MaterialPatch& patch);
// A new material's file ("openrts-material/1"), a line a field; `comment`:
// its first line, without the //.
[[nodiscard]] std::string write_material(const MaterialPatch& patch, std::string_view comment = {});
// A material's file with its fields made `patch`'s: only those that differ
// are written, in their places (core/json5_edit.hpp): the comments, the order
// and the keys openRTS does not know stay. nullopt with `error`: `text` is no
// material.
[[nodiscard]] std::optional<std::string> edit_material(std::string_view text, const MaterialPatch& patch, std::string& error);

// Which primitives of a shape an entry is for. Every field given has to
// match: `name` the primitive state's label in the shape, `image` its
// texture's file name (case does not count), `matrix` the node it hangs on,
// `index` its index among the shape's primitive states. Matching more than
// one applies to none (a warning names them) unless `all` says so.
struct PrimitiveSelector {
    std::optional<std::string> name;
    std::optional<std::string> image;
    std::optional<std::string> matrix;
    std::optional<std::uint32_t> index;
    bool all = false;
    bool operator==(const PrimitiveSelector&) const = default;
};

struct ShapeMaterialEntry {
    PrimitiveSelector match;
    MaterialPatch patch;
    int line = 0; // in its file
    std::optional<MaterialMap> material; // a shared material's file, under `patch` (a project's: the build writes it out)
};

// A shape's material file (`<shape>.material.json5`, "openrts-shape-material/1").
struct ShapeMaterialFile {
    std::vector<ShapeMaterialEntry> primitives;
    std::vector<std::string> warnings;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
    [[nodiscard]] bool empty() const noexcept { return primitives.empty(); }
};
// `shared`: a project's, its entries may name shared materials (else a
// warning: only the build reads them).
[[nodiscard]] ShapeMaterialFile parse_shape_material(std::string_view text, std::string_view file, bool shared = false);
// As the inspector writes it (machine-written: its own file in a mod, no
// comments kept); maps named relative to `file`'s folder as they came.
// `comment`: its first line instead of the inspector's.
[[nodiscard]] std::string write_shape_material(const ShapeMaterialFile& data, std::string_view comment = {});
// A shape's material file with the shared material `material` (a path from
// its folder) laid on the part `match`: the part's entry made only that, and
// the last, so no other lies over it; `material` empty: the part's entry taken
// out. The other entries and the comments stay; `text` empty: a new file.
// nullopt with `error`: `text` is no shape's material file.
[[nodiscard]] std::optional<std::string> assign_material(std::string_view text, const PrimitiveSelector& match, std::string_view material,
                                                         std::string& error);

// What identifies a primitive state of a shape.
struct PrimitiveSignature {
    std::uint32_t index{};
    std::string name;   // the primitive state's label
    std::string image;  // its texture's file name, lower case
    std::string shader;
    std::string matrix; // the node of its vertex state
    std::int32_t light_material = -5;
};
[[nodiscard]] std::vector<PrimitiveSignature> primitive_signatures(const ShapeModel& model);
// The primitive states each entry of `file` is for (none when it matches
// nothing, or several without `all`); `warnings` gets why.
[[nodiscard]] std::vector<std::vector<std::uint32_t>> select_primitives(std::span<const PrimitiveSignature> primitives,
                                                                        const ShapeMaterialFile& file, std::vector<std::string>& warnings);
// The steadiest selector of primitive `index` that matches it alone: its
// name if no other has it, else its image and node, else its index and image.
[[nodiscard]] PrimitiveSelector stable_selector(std::span<const PrimitiveSignature> primitives, std::uint32_t index);

// The material file beside a texture: `body.ace` -> `body.material.json5`
// (the same folder; the texture's extension dropped).
[[nodiscard]] std::string texture_material_name(std::string_view texture_file);
// The material file beside a shape: `loco.s` -> `loco.s.material.json5`.
[[nodiscard]] std::string shape_material_name(std::string_view shape_file);

} // namespace openrts::formats
