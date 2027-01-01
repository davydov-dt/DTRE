// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "model_builder.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

#include <openrts/assets/texture.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/formats/png_file.hpp>

#include "../../formats/src/cp1251.hpp"
#include "../../formats/src/text_tokenizer.hpp"

namespace openrts::assets::detail {

std::string lower_ascii(const std::string_view text) {
    std::string out(text);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

std::string as_utf8(const std::string_view text) {
    return formats::detail::valid_utf8(text) ? std::string(text) : formats::detail::cp1251_to_utf8(text);
}

std::string from_utf16(const std::string_view bytes) {
    if (!bytes.starts_with("\xFF\xFE")) return {};
    std::string error; // half a letter at its end left out
    return formats::detail::decode_text(bytes.substr(0, bytes.size() & ~std::size_t{1}), error).value_or(std::string{});
}

std::string_view file_part(const std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

std::optional<int> level_of_name(const std::string_view name) {
    const auto low = lower_ascii(name);
    const auto at = low.rfind("_lod");
    if (at == std::string::npos || at + 4 >= low.size()) return std::nullopt;
    int n = 0;
    for (std::size_t i = at + 4; i < low.size(); ++i) {
        if (low[i] < '0' || low[i] > '9') return std::nullopt;
        n = n * 10 + (low[i] - '0');
        if (n > 15) return std::nullopt;
    }
    return n;
}

float real(const double value) {
    return std::isnan(value) ? 0.0f : static_cast<float>(std::clamp(value, -1e30, 1e30));
}

float on_image(const double value) { return std::abs(value) <= 1e6 ? static_cast<float>(value) : 0.0f; }

std::uint8_t srgb_byte(const float linear) {
    const float v = std::clamp(linear, 0.0f, 1.0f);
    const float s = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    return static_cast<std::uint8_t>(std::lround(s * 255.0f));
}

std::uint32_t pack_colour(const std::array<float, 4>& c) {
    const auto byte = [](const float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return byte(c[3]) << 24 | byte(c[0]) << 16 | byte(c[1]) << 8 | byte(c[2]);
}

GuessedUnit guess_unit(const double largest_side) {
    if (largest_side <= 60.0) return {1.0f, ImportText::unit_metres};
    if (largest_side <= 3000.0) return {0.01f, ImportText::unit_centimetres};
    return {0.001f, ImportText::unit_millimetres};
}

// --- the images ------------------------------------------------------------

namespace {

Texture import_any(const std::string_view bytes, const std::string_view extension) {
    if (extension == ".ace") return import_ace(bytes);
    if (extension == ".ktx2") return import_ktx2(bytes);
    return import_image(bytes, extension);
}

// What an image is by its first bytes; "" one without a mark (a TGA).
std::string kind_of_image(const std::string_view bytes) {
    const auto starts = [&](const std::string_view mark) { return bytes.substr(0, mark.size()) == mark; };
    if (starts("\x89PNG")) return ".png";
    if (starts("\xFF\xD8\xFF")) return ".jpg";
    if (starts("BM")) return ".bmp";
    if (starts("DDS ")) return ".dds";
    if (starts("8BPS")) return ".psd";
    if (starts("GIF8")) return ".gif";
    if (starts("\xABKTX")) return ".ktx2";
    if (starts(std::string_view("II*\0", 4)) || starts(std::string_view("MM\0*", 4))) return ".tif";
    if (starts("RIFF") && bytes.size() >= 12 && bytes.substr(8, 4) == "WEBP") return ".webp";
    return {};
}

} // namespace

ImageFinder::Look look_at(const std::uint32_t width, const std::uint32_t height, const std::span<const std::uint8_t> rgba) {
    ImageFinder::Look out;
    if (width == 0 || height == 0 || rgba.size() < std::size_t{width} * height * 4) return out;
    // At most 512 x 512 of its texels.
    const auto step = (std::max)(1u, static_cast<std::uint32_t>(std::ceil(std::sqrt(static_cast<double>(width) * height / 262144.0))));
    const auto texel = [&](const std::uint32_t x, const std::uint32_t y) { return rgba.data() + (std::size_t{y} * width + x) * 4; };
    std::size_t count = 0, open = 0, partly = 0, unit = 0;
    double red = 0.0, green = 0.0;
    double both = 0.0, down_across = 0.0, across_down = 0.0;
    // The slope the texel's normal gives across and up the image.
    const auto slope = [](const std::uint8_t* t) {
        const double z = (std::max)(0.15, t[2] / 127.5 - 1.0);
        return std::array{(t[0] / 127.5 - 1.0) / z, (t[1] / 127.5 - 1.0) / z};
    };
    for (std::uint32_t y = 0; y < height; y += step)
        for (std::uint32_t x = 0; x < width; x += step) {
            const auto* t = texel(x, y);
            ++count;
            if (t[3] < 250) {
                ++open;
                if (t[3] > 16 && t[3] < 235) ++partly;
            }
            const double nx = t[0] / 127.5 - 1.0, ny = t[1] / 127.5 - 1.0, nz = t[2] / 127.5 - 1.0;
            const double length = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (nz > 0.0 && length > 0.75 && length < 1.25) ++unit;
            red += nx;
            green += ny;
            if (x == 0 || y == 0 || x + 1 >= width || y + 1 >= height) continue;
            const double a = slope(texel(x, y + 1))[0] - slope(texel(x, y - 1))[0];
            const double b = slope(texel(x + 1, y))[1] - slope(texel(x - 1, y))[1];
            both += a * b;
            down_across += a * a;
            across_down += b * b;
        }
    // A single speck of alpha is a painter's slip, one that hides it all a
    // channel left empty.
    if (open * 2000 > count && open * 100 < count * 99) out.alpha = partly * 2 > open ? ImageFinder::Look::Alpha::soft : ImageFinder::Look::Alpha::cut;
    const auto n = static_cast<double>(count);
    out.normal_map = static_cast<double>(unit) > 0.9 * n && std::abs(red / n) < 0.25 && std::abs(green / n) < 0.25;
    // A relief's slope across changes going down as its slope down changes
    // going across. With the green up these two of a normal map are
    // opposite, with it down the same.
    if (out.normal_map && down_across > 0.0 && across_down > 0.0) out.green_down = both / std::sqrt(down_across * across_down) > 0.2;
    return out;
}

ImageFinder::ImageFinder(ModelImport& out, const std::string_view model_name, const ModelFileReader& read, const ModelImportOptions& options)
    : out_(out), base_(file_part(model_name)), read_(read), options_(options) {}

std::string ImageFinder::find(const std::span<const std::string> written) {
    std::string missing;
    for (const auto& path : written) {
        const auto name = as_utf8(path);
        const std::string part(file_part(name));
        if (part.empty()) continue;
        if (const auto it = found_.find(name); it != found_.end()) {
            if (!it->second.empty()) return it->second;
            continue;
        }
        std::string where;
        if (!options_.exists) {
            // As it is written.
            where = model_file_name(name).value_or(std::string{});
        } else {
            where = find_model_image(base_, name, options_.exists).value_or(std::string{});
            const bool found = !where.empty();
            out_.files.push_back({.name = found ? where : model_file_name(name).value_or(part), .written = name, .found = found});
            if (!found && missing.empty()) missing = name;
        }
        found_.emplace(name, where);
        if (!where.empty()) return where;
    }
    if (!missing.empty()) {
        // There, but of a kind openRTS does not read (.tif, .psd)?
        const std::string part(file_part(missing));
        const auto dot = part.rfind('.');
        const bool readable = dot != std::string::npos && texture_source(std::string_view(part).substr(dot));
        const auto beside = [&](const std::string_view path) {
            const auto file = model_file_name(path);
            return file && options_.exists(*file);
        };
        if (!readable && (beside(missing) || beside(part))) say(out_.warnings, ImportText::texture_kind, {part});
        else say(out_.warnings, ImportText::texture_missing, {part});
    }
    return {};
}

std::string ImageFinder::add(std::string bytes, const std::string& extension, const char* kind) {
    const auto number = std::string_view(kind) == "colour" ? colours_.size() : out_.embedded.size();
    auto name = base_ + "." + kind + std::to_string(number) + extension;
    out_.embedded.push_back({.name = name, .bytes = std::move(bytes), .extension = extension});
    return name;
}

std::string ImageFinder::carry(std::string bytes, const std::string_view kind, const std::string_view name) {
    const std::string shown = name.empty() ? base_ + ".image" + std::to_string(out_.embedded.size()) : as_utf8(file_part(name));
    auto extension = kind_of_image(bytes);
    if (extension.empty()) extension = lower_ascii(kind);
    if (!texture_source(extension)) {
        say(out_.warnings, ImportText::texture_kind, {shown});
        return {};
    }
    const auto texture = import_any(bytes, extension);
    if (!texture.ok()) {
        say(out_.warnings, ImportText::texture_unread, {shown});
        return {};
    }
    auto made = add(std::move(bytes), extension, "image");
    looks_.emplace(made, look_at(texture.image.width, texture.image.height, texture.image.pixels));
    return made;
}

std::string ImageFinder::colour(const std::array<float, 4>& linear) {
    const std::array<std::uint8_t, 4> rgba{srgb_byte(linear[0]), srgb_byte(linear[1]), srgb_byte(linear[2]),
                                           static_cast<std::uint8_t>(std::lround(std::clamp(linear[3], 0.0f, 1.0f) * 255.0f))};
    const auto packed = static_cast<std::uint32_t>(rgba[0]) << 24 | static_cast<std::uint32_t>(rgba[1]) << 16
        | static_cast<std::uint32_t>(rgba[2]) << 8 | rgba[3];
    if (const auto it = colours_.find(packed); it != colours_.end()) return it->second;
    std::vector<std::uint8_t> pixels;
    for (int i = 0; i < 16; ++i) pixels.insert(pixels.end(), rgba.begin(), rgba.end());
    auto name = add(formats::encode_png(4, 4, pixels), ".png", "colour");
    colours_.emplace(packed, name);
    return name;
}

std::optional<ImageFinder::Pixels> ImageFinder::decode(const std::string& image) {
    std::string bytes, extension;
    for (const auto& carried : out_.embedded)
        if (carried.name == image) {
            bytes = carried.bytes;
            extension = carried.extension;
        }
    if (extension.empty()) {
        if (!read_) return std::nullopt;
        auto read = read_(image);
        if (!read) return std::nullopt;
        bool known = false;
        for (auto& file : out_.files)
            if (file.found && !file.written.empty() && file.name == image) known = file.read = true;
        if (!known) out_.files.push_back({.name = image, .written = image, .found = true, .read = true});
        bytes = std::move(*read);
        extension = lower_ascii(std::string_view(image).substr((std::min)(image.rfind('.'), image.size())));
    }
    auto texture = import_any(bytes, extension);
    if (!texture.ok() || texture.image.pixels.size() < std::size_t{texture.image.width} * texture.image.height * 4) return std::nullopt;
    return Pixels{.width = texture.image.width, .height = texture.image.height, .rgba = std::move(texture.image.pixels)};
}

const ImageFinder::Look& ImageFinder::look(const std::string& image) {
    if (const auto it = looks_.find(image); it != looks_.end()) return it->second;
    const auto pixels = decode(image);
    return looks_.emplace(image, pixels ? look_at(pixels->width, pixels->height, pixels->rgba) : Look{}).first->second;
}

std::string ImageFinder::with_alpha(const std::string& image, const std::string& mask) {
    const auto key = std::pair{image, mask};
    if (const auto it = masked_.find(key); it != masked_.end()) return it->second;
    std::string made;
    const auto picture = decode(image), alpha = decode(mask);
    if (picture && alpha) {
        // The mask's own alpha when it has one, else its grey.
        const bool own = look_at(alpha->width, alpha->height, alpha->rgba).alpha != Look::Alpha::none;
        const auto width = (std::max)(picture->width, alpha->width), height = (std::max)(picture->height, alpha->height);
        std::vector<std::uint8_t> pixels(std::size_t{width} * height * 4);
        const auto at = [](const Pixels& p, const std::uint32_t x, const std::uint32_t y, const std::uint32_t w, const std::uint32_t h) {
            const auto sx = static_cast<std::uint32_t>(std::uint64_t{x} * p.width / w), sy = static_cast<std::uint32_t>(std::uint64_t{y} * p.height / h);
            return p.rgba.data() + (std::size_t{sy} * p.width + sx) * 4;
        };
        for (std::uint32_t y = 0; y < height; ++y)
            for (std::uint32_t x = 0; x < width; ++x) {
                const auto* c = at(*picture, x, y, width, height);
                const auto* a = at(*alpha, x, y, width, height);
                auto* p = pixels.data() + (std::size_t{y} * width + x) * 4;
                std::copy(c, c + 3, p);
                p[3] = own ? a[3] : static_cast<std::uint8_t>((a[0] * 54u + a[1] * 183u + a[2] * 19u) >> 8);
            }
        const auto look = look_at(width, height, pixels);
        made = add(formats::encode_png(width, height, pixels), ".png", "image");
        looks_.emplace(made, look);
    }
    masked_.emplace(key, made);
    return made;
}

// --- the model ---------------------------------------------------------------

ModelBuilder::ModelBuilder(ModelImport& out, ImageFinder& images, const ModelImportOptions& options)
    : out_(out), images_(images), options_(options) {}

std::int32_t ModelBuilder::add_node(std::string name, const std::int32_t parent, const std::array<float, 3>& offset) {
    auto& m = out_.model;
    m.nodes.push_back({.values = {1, 0, 0, 0, 1, 0, 0, 0, 1, offset[0], offset[1], offset[2]}, .name = std::move(name)});
    m.parents.push_back(parent);
    return static_cast<std::int32_t>(m.nodes.size() - 1);
}

std::size_t ModelBuilder::add_material(SourceMaterial material) {
    // Wholly unseen: an exporter's slip rather than a wish.
    if (material.opacity < 0.01f) material.opacity = 1.0f;
    // Its alpha in an image of its own: the two made one.
    if (!material.opacity_image.empty() && material.opacity_image != material.image) {
        const auto picture = material.image.empty() ? images_.colour({material.colour[0], material.colour[1], material.colour[2], 1.0f}) : material.image;
        auto merged = images_.with_alpha(picture, material.opacity_image);
        if (!merged.empty()) material.image = merged;
        material.opacity_image = std::move(merged);
    }
    materials_.push_back(std::move(material));
    return materials_.size() - 1;
}

std::uint32_t ModelBuilder::image_index(const std::string& image) {
    if (const auto it = image_index_.find(image); it != image_index_.end()) return it->second;
    const auto index = static_cast<std::uint32_t>(out_.model.images.size());
    out_.model.images.push_back(image);
    image_index_.emplace(image, index);
    return index;
}

std::uint32_t ModelBuilder::drawn_material(const std::size_t material, const std::int32_t node) {
    const auto key = std::pair{material, node};
    if (const auto it = drawn_.find(key); it != drawn_.end()) return it->second;
    const auto& source = materials_[material];
    const auto alpha = source.opacity_image.empty() ? ImageFinder::Look::Alpha::none : images_.look(source.opacity_image).alpha;
    const bool blend = source.opacity < 0.995f || alpha == ImageFinder::Look::Alpha::soft;
    // An image with cut-out places whose material says nothing of them:
    // leaves and railings exported without that link.
    const bool cut = !blend
        && (alpha == ImageFinder::Look::Alpha::cut
            || (source.opacity_image.empty() && !source.image.empty() && images_.look(source.image).alpha == ImageFinder::Look::Alpha::cut));

    Material made;
    made.name = source.name.empty() ? "material" : source.name;
    made.shader = blend ? "BlendATexDiff" : "TexDiff";
    made.alpha_test = cut ? 1 : 0;
    made.vertex_state = true;
    made.node = node;
    made.light_material = source.unlit ? -8 : -5; // -8: full bright
    const auto image = source.image.empty() ? images_.colour({source.colour[0], source.colour[1], source.colour[2], source.opacity}) : source.image;
    made.textures.push_back({.image = image_index(image), .filter = "MipLinear", .mip_bias = 0.0f});
    made.texture_count = 1;

    formats::MaterialPatch patch;
    const auto map = [](const std::string& path, const bool second) {
        return formats::MaterialMap{.path = path, .from = {}, .uv = static_cast<std::uint8_t>(second ? 1 : 0)};
    };
    if (!source.image.empty() && source.opacity < 0.995f) patch.base_color_factor = std::array{1.0f, 1.0f, 1.0f, source.opacity};
    if (source.roughness) patch.roughness = std::clamp(*source.roughness, 0.0f, 1.0f);
    if (source.metallic) patch.metallic = std::clamp(*source.metallic, 0.0f, 1.0f);
    if (!source.roughness_image.empty() && source.roughness_image == source.metallic_image) {
        // One image for both: packed as glTF's, its red an occlusion only
        // when the occlusion's image is the same.
        patch.orm = map(source.roughness_image, source.roughness_uv2);
        patch.layout = formats::OrmLayout::orm;
        if (source.occlusion_image != source.roughness_image) {
            if (source.occlusion_image.empty()) patch.ao_strength = 0.0f;
            else patch.ao_map = map(source.occlusion_image, source.occlusion_uv2);
        }
    } else {
        if (!source.roughness_image.empty()) patch.roughness_map = map(source.roughness_image, source.roughness_uv2);
        if (!source.metallic_image.empty()) patch.metallic_map = map(source.metallic_image, source.metallic_uv2);
        if (!source.occlusion_image.empty()) patch.ao_map = map(source.occlusion_image, source.occlusion_uv2);
    }
    if (!source.normal_image.empty()) {
        patch.normal = map(source.normal_image, source.normal_uv2);
        patch.normal_y = images_.look(source.normal_image).green_down ? formats::NormalY::down : formats::NormalY::up;
        if (source.normal_strength != 1.0f) patch.normal_strength = std::clamp(source.normal_strength, 0.0f, 2.0f);
    }
    if (!source.emission_image.empty()) patch.emissive = map(source.emission_image, source.emission_uv2);
    // Its brightness past 1 as the strength, the colour kept within 1.
    const float brightest = (std::max)({source.emission[0], source.emission[1], source.emission[2]});
    if (brightest > 0.0f) {
        const float strength = (std::max)(1.0f, brightest);
        patch.emissive_factor = std::array{source.emission[0] / strength, source.emission[1] / strength, source.emission[2] / strength};
        if (strength > 1.0f) patch.emissive_strength = (std::min)(strength, 100.0f);
    }
    patch.alpha_mode = blend ? formats::AlphaMode::blend : cut ? formats::AlphaMode::mask : formats::AlphaMode::opaque;
    if (cut) patch.alpha_cutoff = 0.5f;
    if (source.two_sided || options_.two_sided) patch.double_sided = true;

    const auto index = static_cast<std::uint32_t>(out_.model.materials.size());
    out_.model.materials.push_back(std::move(made));
    out_.model.material_patches.push_back(std::move(patch));
    drawn_.emplace(key, index);
    return index;
}

std::size_t ModelBuilder::part(const std::int32_t node, const std::size_t material, const std::uint8_t level) {
    const std::array<std::size_t, 3> key{static_cast<std::size_t>(level), static_cast<std::size_t>(node), material};
    if (const auto it = part_of_.find(key); it != part_of_.end()) return it->second;
    parts_.push_back({.node = node, .material = material, .level = level});
    part_of_.emplace(key, parts_.size() - 1);
    return parts_.size() - 1;
}

std::uint32_t ModelBuilder::vertex(Part& part, const Vertex& v) {
    static_assert(sizeof(Vertex) == 12 * 4);
    const auto bytes = [](const Vertex& vertex) { return std::string_view(reinterpret_cast<const char*>(&vertex), sizeof(Vertex)); };
    if ((part.vertices.size() + 1) * 10 > part.table.size() * 7) {
        std::vector<std::uint32_t> table((std::max)(std::size_t{64}, part.table.size() * 2), 0);
        for (std::uint32_t i = 0; i < part.vertices.size(); ++i) {
            auto at = core::hash64(bytes(part.vertices[i])) & (table.size() - 1);
            while (table[at]) at = (at + 1) & (table.size() - 1);
            table[at] = i + 1;
        }
        part.table = std::move(table);
    }
    auto at = core::hash64(bytes(v)) & (part.table.size() - 1);
    for (; part.table[at]; at = (at + 1) & (part.table.size() - 1))
        if (std::memcmp(&part.vertices[part.table[at] - 1], &v, sizeof(Vertex)) == 0) return part.table[at] - 1;
    part.vertices.push_back(v);
    part.table[at] = static_cast<std::uint32_t>(part.vertices.size());
    return part.table[at] - 1;
}

void ModelBuilder::triangle(const std::size_t part, const Vertex& a, const Vertex& b, const Vertex& c) {
    const double u[3]{double{b.position[0]} - a.position[0], double{b.position[1]} - a.position[1], double{b.position[2]} - a.position[2]};
    const double w[3]{double{c.position[0]} - a.position[0], double{c.position[1]} - a.position[1], double{c.position[2]} - a.position[2]};
    const double n[3]{u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
    if (!(n[0] * n[0] + n[1] * n[1] + n[2] * n[2] > 0.0)) return;
    auto& into = parts_[part];
    for (const auto* corner : {&a, &b, &c}) {
        // -0 and 0 the same vertex.
        Vertex v = *corner;
        for (auto& x : v.position) x += 0.0f;
        for (auto& x : v.normal) x += 0.0f;
        for (auto& x : v.uv) x += 0.0f;
        for (auto& x : v.uv2) x += 0.0f;
        into.indices.push_back(vertex(into, v));
    }
    ++triangles_;
}

bool ModelBuilder::finish(const std::vector<float>& file_distances) {
    auto& m = out_.model;
    // A node's place in the model: only moves up the chain.
    std::vector<std::array<float, 3>> place(m.nodes.size());
    for (std::size_t i = 0; i < m.nodes.size(); ++i) {
        const auto& v = m.nodes[i].values;
        place[i] = {v[9], v[10], v[11]};
        if (const auto parent = m.parents[i]; parent >= 0 && static_cast<std::size_t>(parent) < i)
            for (std::size_t c = 0; c < 3; ++c) place[i][c] += place[static_cast<std::size_t>(parent)][c];
    }
    std::array<float, 3> low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    std::size_t vertices = 0, indices = 0;
    for (const auto& part : parts_) {
        vertices += part.vertices.size();
        indices += part.indices.size();
    }
    m.vertices.reserve(vertices);
    m.indices.reserve(indices);
    for (auto& part : parts_) {
        if (part.indices.empty()) continue;
        const auto material = drawn_material(part.material, part.node);
        const auto base = static_cast<std::uint32_t>(m.vertices.size());
        const auto first = static_cast<std::uint32_t>(m.indices.size());
        const auto count = static_cast<std::uint32_t>(part.indices.size());
        for (const auto& v : part.vertices) {
            for (std::size_t c = 0; c < 3; ++c) {
                const float at = v.position[c] + place[static_cast<std::size_t>(part.node)][c];
                low[c] = (std::min)(low[c], at);
                high[c] = (std::max)(high[c], at);
            }
            m.vertices.push_back(v);
        }
        for (const auto index : part.indices) m.indices.push_back(base + index);
        m.draws.push_back({.first_index = first, .index_count = count, .material = material, .node = part.node, .level = part.level});
        // Its back: its own vertices facing it.
        if (options_.two_sided || materials_[part.material].two_sided) {
            const auto back = static_cast<std::uint32_t>(m.vertices.size());
            for (auto v : part.vertices) {
                for (auto& x : v.normal) x = -x;
                m.vertices.push_back(v);
            }
            const auto back_first = static_cast<std::uint32_t>(m.indices.size());
            for (std::size_t i = 0; i + 2 < part.indices.size(); i += 3)
                for (const std::size_t k : {i, i + 2, i + 1}) m.indices.push_back(back + part.indices[k]);
            m.draws.push_back({.first_index = back_first, .index_count = count, .material = material, .node = part.node, .level = part.level});
        }
        part = {};
    }
    if (m.draws.empty()) return false;
    m.bounds_low = low;
    m.bounds_high = high;
    set_levels(m, options_.lod_distances, file_distances);
    return true;
}

// --- shared --------------------------------------------------------------------

void set_levels(Model& m, const std::vector<float>& settings, const std::vector<float>& file) {
    std::vector<std::uint8_t> used;
    for (const auto& draw : m.draws)
        if (std::find(used.begin(), used.end(), draw.level) == used.end()) used.push_back(draw.level);
    std::sort(used.begin(), used.end());
    for (auto& draw : m.draws) draw.level = static_cast<std::uint8_t>(std::find(used.begin(), used.end(), draw.level) - used.begin());
    m.level_distances.clear();
    if (used.size() < 2) return;
    for (std::size_t l = 0; l < used.size(); ++l) {
        if (l < settings.size()) {
            m.level_distances.push_back(settings[l]);
            continue;
        }
        const float before = l ? m.level_distances.back() : 0.0f;
        const bool last = l + 1 == used.size();
        // The file's, unless it leaves them out (a group made without its
        // distances has 0 for each).
        const float said = !last && settings.empty() && used[l] < file.size() ? file[used[l]] : 0.0f;
        const float usual = last ? 100000.0f : 100.0f * std::pow(4.0f, static_cast<float>(l));
        m.level_distances.push_back(std::isfinite(said) && said > before ? said : (std::max)(usual, before * 4.0f));
    }
}

namespace {

// Every node's first animation in the first one; a node's further ones stay.
void join_animations(Model& m) {
    if (m.animations.size() < 2) return;
    std::vector<Animation> joined;
    joined.push_back(std::move(m.animations.front()));
    std::set<std::int32_t> moved;
    for (const auto& node : joined.front().nodes) moved.insert(node.matrix_index);
    for (std::size_t i = 1; i < m.animations.size(); ++i) {
        auto& animation = m.animations[i];
        auto& first = joined.front();
        if (animation.frame_rate == first.frame_rate) {
            std::vector<formats::ShapeAnimationNode> further;
            for (auto& node : animation.nodes) {
                if (!moved.insert(node.matrix_index).second) {
                    further.push_back(std::move(node));
                    continue;
                }
                first.frame_count = (std::max)(first.frame_count, animation.frame_count);
                first.nodes.push_back(std::move(node));
            }
            animation.nodes = std::move(further);
        }
        if (!animation.nodes.empty()) joined.push_back(std::move(animation));
    }
    m.animations = std::move(joined);
}

} // namespace

void complete_model(ModelImport& out, const ModelImportOptions& options) {
    auto& m = out.model;
    join_animations(m);
    if (options.on_ground && !m.draws.empty()) {
        const std::array<float, 3> move{-(m.bounds_low[0] + m.bounds_high[0]) * 0.5f, -m.bounds_low[1], -(m.bounds_low[2] + m.bounds_high[2]) * 0.5f};
        const auto root = [&](const std::int32_t node) { return node >= 0 && static_cast<std::size_t>(node) < m.parents.size() && m.parents[static_cast<std::size_t>(node)] < 0; };
        for (std::size_t c = 0; c < 3; ++c) {
            for (std::size_t i = 0; i < m.nodes.size(); ++i)
                if (root(static_cast<std::int32_t>(i))) m.nodes[i].values[9 + c] += move[c];
            for (auto& animation : m.animations)
                for (auto& node : animation.nodes)
                    if (root(node.matrix_index))
                        for (auto& key : node.positions) key.value[c] += move[c];
            m.bounds_low[c] += move[c];
            m.bounds_high[c] += move[c];
        }
        if (m.rig) {
            // The bones' roots with their clips, and the vertices they hold.
            const glm::vec3 by(move[0], move[1], move[2]);
            auto rig = std::make_shared<anim::Rig>(*m.rig);
            for (auto& joint : rig->joints)
                if (joint.parent < 0) joint.rest.move += by;
            for (auto& bone : rig->bones)
                for (auto& row : bone.inverse_bind.rows) row.w -= glm::dot(glm::vec3(row), by);
            for (auto& clip : rig->clips) {
                auto moved = std::make_shared<anim::Clip>(*clip);
                for (const auto& track : moved->tracks)
                    if (rig->joints[track.joint].parent < 0)
                        for (std::uint32_t k = 0; k < track.move.count; ++k) moved->vectors[track.move.first + k] += by;
                clip = std::move(moved);
            }
            m.rig = std::move(rig);
            for (std::size_t v = 0; v < m.vertices.size() && v < m.influences.size(); ++v)
                if (m.influences[v].tied())
                    for (std::size_t c = 0; c < 3; ++c) m.vertices[v].position[c] += move[c];
        }
    }
    // openRTS never moves the first node, animated or not (RTS's rule,
    // formats/shape_animation.hpp).
    const bool first_moves = std::any_of(m.animations.begin(), m.animations.end(), [](const Animation& a) {
        return std::any_of(a.nodes.begin(), a.nodes.end(), [](const auto& node) { return node.matrix_index == 0; });
    });
    if (first_moves) {
        m.nodes.insert(m.nodes.begin(), NodeMatrix{.values = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, .name = "MAIN"});
        for (auto& parent : m.parents) ++parent; // a root's -1: MAIN
        m.parents.insert(m.parents.begin(), -1);
        for (auto& draw : m.draws)
            if (draw.node >= 0) ++draw.node;
        for (auto& material : m.materials)
            if (material.node >= 0) ++material.node;
        for (auto& animation : m.animations)
            for (auto& node : animation.nodes)
                if (node.matrix_index >= 0) ++node.matrix_index;
    }
    // The drawn wheels, as an MSTS shape's.
    const bool wheels = std::any_of(m.nodes.begin(), m.nodes.end(), [](const NodeMatrix& node) { return lower_ascii(node.name).starts_with("wheels"); });
    if (wheels) {
        formats::ShapeModel shape;
        shape.vertices = m.vertices;
        shape.indices = m.indices;
        shape.matrices = m.nodes;
        shape.hierarchy = m.parents;
        for (const auto& draw : m.draws)
            shape.draws.push_back({.first_index = draw.first_index, .index_count = draw.index_count, .primitive_state_index = 0,
                                   .matrix_index = draw.node, .level = draw.level});
        m.wheels = formats::shape_wheels(shape);
    }
    if (const auto count = triangle_count(m); count > detailed_triangles) say(out.warnings, ImportText::detailed, {std::to_string(count)});
}

void fail(ModelImport& out, const ImportText text, std::vector<std::string> values) {
    ImportMessage message{text, std::move(values)};
    out.model.error = message.english();
    out.failure = std::move(message);
}

} // namespace openrts::assets::detail
