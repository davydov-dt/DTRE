// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What the importers of other programs' models have in common
// (assets/model_import.hpp): the images a model names, found beside it or
// carried in it, and a model put together from triangles and materials.

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/assets/model_import.hpp>

namespace openrts::assets::detail {

[[nodiscard]] std::string lower_ascii(std::string_view text);
// A text of a file as UTF-8: as it is, or read as cp1251 (the older
// programs' names on a Cyrillic Windows).
[[nodiscard]] std::string as_utf8(std::string_view text);
// Windows's own 16-bit text (it begins with FF FE) as UTF-8; "" when it is not one.
[[nodiscard]] std::string from_utf16(std::string_view bytes);
// A path's last part, whichever way its slashes lean.
[[nodiscard]] std::string_view file_part(std::string_view path);
// A node's name ending in _LOD<n> (any case, n to 15): n.
[[nodiscard]] std::optional<int> level_of_name(std::string_view name);
// A file's number, however huge, as a float a few of which still add up; a
// broken one is 0.
[[nodiscard]] float real(double value);
// A place on an image: 0 for one no float holds to a texel.
[[nodiscard]] float on_image(double value);
// Linear to sRGB, a byte.
[[nodiscard]] std::uint8_t srgb_byte(float linear);
// A vertex colour (r, g, b, a in 0..1) as 0xAARRGGBB.
[[nodiscard]] std::uint32_t pack_colour(const std::array<float, 4>& rgba);

// The unit of a file that does not say it, by its largest side in its own
// units: a model of this simulator is from a door handle to a station.
struct GuessedUnit {
    float metres = 1.0f;
    ImportText said = ImportText::unit_metres;
};
[[nodiscard]] GuessedUnit guess_unit(double largest_side);

// The images of one model.
class ImageFinder {
public:
    ImageFinder(ModelImport& out, std::string_view model_name, const ModelFileReader& read, const ModelImportOptions& options);

    // The first of `written` (the image's paths as the model's file has
    // them) that is beside the model (find_model_image), as Model::images
    // names it; "" when none is there or openRTS does not read its kind,
    // which is said. Each path looked for is kept, found or not
    // (ModelImport::files): one that comes later is a reason to read the
    // model again.
    [[nodiscard]] std::string find(std::span<const std::string> written);
    [[nodiscard]] std::string find(const std::string& written) { return find(std::span(&written, 1)); }

    // An image the file carries, written beside the model by the build. Its
    // kind is by its own bytes, then by `kind` (".png" ...); "" when it does
    // not decode, which is said with `name`.
    [[nodiscard]] std::string carry(std::string bytes, std::string_view kind, std::string_view name);

    // A small image of one colour (linear, its alpha as it is).
    [[nodiscard]] std::string colour(const std::array<float, 4>& linear);

    // `image` with `mask`'s alpha (its grey when it has none) as its own.
    [[nodiscard]] std::string with_alpha(const std::string& image, const std::string& mask);

    // What an image holds. cut: its alpha is there or not (a fence, leaves),
    // soft: partly there (glass). normal_map: by its colours; green_down:
    // its green points down (DirectX), by its relief, which only one of the
    // two makes a surface of.
    struct Look {
        enum class Alpha : std::uint8_t { none, cut, soft } alpha = Alpha::none;
        bool normal_map = false;
        bool green_down = false;
    };
    [[nodiscard]] const Look& look(const std::string& image);

private:
    struct Pixels {
        std::uint32_t width = 0, height = 0;
        std::vector<std::uint8_t> rgba;
    };
    [[nodiscard]] std::optional<Pixels> decode(const std::string& image);
    std::string add(std::string bytes, const std::string& extension, const char* kind);

    ModelImport& out_;
    std::string base_; // the model's file name
    const ModelFileReader& read_;
    const ModelImportOptions& options_;
    std::map<std::string, std::string> found_;     // by the path as written
    std::map<std::uint32_t, std::string> colours_; // by the colour
    std::map<std::pair<std::string, std::string>, std::string> masked_;
    std::map<std::string, Look> looks_;
};

// The model's images looked at: a normal map by its colours, and whether
// its green points down (ImageFinder::Look).
[[nodiscard]] ImageFinder::Look look_at(std::uint32_t width, std::uint32_t height, std::span<const std::uint8_t> rgba);

// A material as an OBJ's MTL or an FBX has it, its images found.
struct SourceMaterial {
    std::string name;
    std::array<float, 3> colour{0.8f, 0.8f, 0.8f}; // linear; without an image
    float opacity = 1.0f;
    std::string image;        // the colour's; "" none
    std::string opacity_image; // may be `image` itself: its alpha
    std::optional<float> roughness, metallic;
    std::string roughness_image, metallic_image, occlusion_image; // each its red; the first two the same: packed as glTF's
    std::string normal_image, emission_image;
    std::array<float, 3> emission{0.0f, 0.0f, 0.0f}; // linear
    float normal_strength = 1.0f;
    // Its maps read by the second uv set.
    bool roughness_uv2 = false, metallic_uv2 = false, occlusion_uv2 = false, normal_uv2 = false, emission_uv2 = false;
    bool two_sided = false;
    bool unlit = false;
};

// A model from triangles: the equal corners of a part made one vertex, a
// part a draw, its material as the model's own PBR layer.
class ModelBuilder {
public:
    ModelBuilder(ModelImport& out, ImageFinder& images, const ModelImportOptions& options);

    // A node standing along the model's axes, `offset` from its parent (m).
    std::int32_t add_node(std::string name, std::int32_t parent, const std::array<float, 3>& offset);
    std::size_t add_material(SourceMaterial material);

    // The triangles drawn with one material on one node at one distance level.
    std::size_t part(std::int32_t node, std::size_t material, std::uint8_t level);
    // A triangle of the part: its corners in the node's space (MSTS's axes),
    // in MSTS's order. One without an area is left out.
    void triangle(std::size_t part, const Vertex& a, const Vertex& b, const Vertex& c);
    [[nodiscard]] std::size_t triangles() const noexcept { return triangles_; }

    // The parts into the model: its draws, bounds and levels. False: there
    // was nothing to draw.
    bool finish(const std::vector<float>& file_distances = {});

private:
    struct Part {
        std::int32_t node = 0;
        std::size_t material = 0;
        std::uint8_t level = 0;
        std::vector<Vertex> vertices;
        std::vector<std::uint32_t> indices;
        std::vector<std::uint32_t> table; // the vertices by their bytes (index + 1; 0 free)
    };
    std::uint32_t vertex(Part& part, const Vertex& v);
    std::uint32_t drawn_material(std::size_t material, std::int32_t node);
    std::uint32_t image_index(const std::string& image);

    ModelImport& out_;
    ImageFinder& images_;
    const ModelImportOptions& options_;
    std::vector<SourceMaterial> materials_;
    std::vector<Part> parts_;
    std::map<std::array<std::size_t, 3>, std::size_t> part_of_;
    std::map<std::pair<std::size_t, std::int32_t>, std::uint32_t> drawn_;
    std::map<std::string, std::uint32_t> image_index_;
    std::size_t triangles_ = 0;
};

// The levels something is drawn on made 0, 1, 2 ... (a model whose nearest
// has nothing would not be seen near by), and their distances: the
// settings', else the file's (`file`, by its own levels) where they grow,
// else 100 m times 4 to the n; the last never cut off. None for one level.
void set_levels(Model& model, const std::vector<float>& settings, const std::vector<float>& file);

// What every importer does with a model it made: its nodes' animations
// joined in the first, the only one openRTS plays (a door and a wheel
// animated each by itself); moved onto the ground when asked
// (ModelImportOptions::on_ground); openRTS never moves a model's first node
// (as RTS), so an animated one gets a still MAIN over it; the wheels of its
// WHEELS* nodes measured; a very detailed one said.
void complete_model(ModelImport& out, const ModelImportOptions& options);

// The failure, in both forms.
void fail(ModelImport& out, ImportText text, std::vector<std::string> values = {});

// A model beyond this is refused: nothing in the simulator draws one well.
inline constexpr std::size_t most_triangles = 10'000'000;
inline constexpr std::size_t detailed_triangles = 500'000;

} // namespace openrts::assets::detail
