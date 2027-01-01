// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/project/materials.hpp>

#include <algorithm>
#include <cmath>
#include <map>

#include <openrts/assets/model_import.hpp>
#include <openrts/formats/png_file.hpp>

namespace openrts::project {

namespace {

[[nodiscard]] char lower(const char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

[[nodiscard]] std::vector<std::string> parts_of(const std::string_view path) {
    std::vector<std::string> out;
    for (std::size_t at = 0; at <= path.size();) {
        const auto slash = (std::min)(path.find_first_of("/\\", at), path.size());
        if (const auto part = path.substr(at, slash - at); !part.empty() && part != ".") out.emplace_back(part);
        at = slash + 1;
    }
    return out;
}

[[nodiscard]] std::string_view folder_of(const std::string_view path) {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash + 1);
}

} // namespace

bool material_file(const std::string_view source) {
    if (source.size() < material_file_suffix.size()) return false;
    const auto tail = source.substr(source.size() - material_file_suffix.size());
    return std::equal(tail.begin(), tail.end(), material_file_suffix.begin(), [](const char a, const char b) { return lower(a) == b; });
}

std::string material_model(const std::string_view source) {
    if (!material_file(source)) return {};
    std::string model(source.substr(0, source.size() - material_file_suffix.size()));
    return assets::model_file(model) != assets::ModelFile::none ? model : std::string();
}

std::string rebased_path(const std::string_view path, const std::string_view from, const std::string_view to) {
    // From Content/ down to the file, then up from `to` as far as they differ.
    std::vector<std::string> whole;
    const auto step = [&](std::string part) {
        if (part == ".." && !whole.empty() && whole.back() != "..") whole.pop_back();
        else whole.push_back(std::move(part));
    };
    for (auto& part : parts_of(from)) step(std::move(part));
    for (auto& part : parts_of(path)) step(std::move(part));
    const auto base = parts_of(to);
    std::size_t common = 0;
    while (common < base.size() && common + 1 < whole.size() && whole[common] == base[common] && whole[common] != "..") ++common;
    std::string out;
    for (auto i = common; i < base.size(); ++i) out += "../";
    for (auto i = common; i < whole.size(); ++i) out += (i > common ? "/" : "") + whole[i];
    return out;
}

std::string colour_picture_name(const std::string_view material) {
    // steel.material.json5 -> steel.material.png
    const auto dot = material.rfind('.');
    return std::string(material.substr(0, dot)) + ".png";
}

std::string colour_picture(const formats::MaterialPatch& material) {
    const auto colour = material.base_color_factor.value_or(std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f});
    // As the renderers read a texture: gamma 2.2, the alpha as it is.
    std::array<std::uint8_t, 4> texel{};
    for (std::size_t k = 0; k < 4; ++k) {
        const float value = std::clamp(colour[k], 0.0f, 1.0f);
        texel[k] = static_cast<std::uint8_t>(std::lround((k < 3 ? std::pow(value, 1.0f / 2.2f) : value) * 255.0f));
    }
    constexpr std::uint32_t side = 4;
    std::vector<std::uint8_t> pixels;
    pixels.reserve(std::size_t{side} * side * 4);
    for (std::uint32_t i = 0; i < side * side; ++i) pixels.insert(pixels.end(), texel.begin(), texel.end());
    return formats::encode_png(side, side, pixels);
}

formats::MaterialPatch placed_material(formats::MaterialPatch shared, const std::string_view file, const std::string_view from, const std::string_view to) {
    auto patch = formats::whole_material(std::move(shared));
    const auto folder = std::string(from) + std::string(folder_of(file));
    if (patch.base_color && patch.base_color->path.empty()) {
        // No picture: its colour's, made beside it, the colour in it.
        patch.base_color->path = colour_picture_name(file.substr(file.rfind('/') + 1));
        patch.base_color_factor = std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f};
    }
    for (auto* map : {&patch.base_color, &patch.orm, &patch.ao_map, &patch.roughness_map, &patch.metallic_map, &patch.normal, &patch.emissive, &patch.height,
                      &patch.snow, &patch.mask})
        if (*map) {
            (*map)->path = rebased_path((*map)->path, folder, to);
            (*map)->from.clear(); // from what names it now
        }
    return patch;
}

WrittenOut write_out_materials(const std::string_view text, const std::string_view source,
                               const std::function<std::optional<std::string>(std::string_view file)>& read) {
    WrittenOut out{.text = std::string(text)};
    auto file = formats::parse_shape_material(text, source, true);
    if (!file.ok()) {
        out.error = file.error;
        return out;
    }
    const auto folder = folder_of(source);
    struct Shared {
        std::optional<formats::MaterialPatch> patch;
    };
    std::map<std::string, Shared> known;
    for (auto& entry : file.primitives) {
        if (!entry.material) continue;
        out.shared = true;
        auto name = entry.material->path;
        std::replace(name.begin(), name.end(), '\\', '/');
        entry.material.reset();
        auto at = known.find(name);
        if (at == known.end()) {
            at = known.emplace(name, Shared{}).first;
            const auto bytes = read ? read(name) : std::nullopt;
            out.files.push_back({.name = name, .found = bytes.has_value()});
            if (!bytes) {
                say(out.notes, assets::ImportText::shared_missing, {name});
            } else if (auto parsed = formats::parse_material(*bytes, name, true); !parsed.ok()) {
                say(out.notes, assets::ImportText::shared_unread, {parsed.error});
            } else {
                at->second.patch = placed_material(std::move(parsed.patch), name, folder, folder);
            }
        }
        if (!at->second.patch) continue;
        auto whole = *at->second.patch;
        whole.merge(entry.patch);
        entry.patch = std::move(whole);
    }
    if (out.shared) out.text = formats::write_shape_material(file, "openRTS's build: this model's materials, the shared ones written out.");
    return out;
}

std::string shared_parts(const std::string_view text) {
    auto file = formats::parse_shape_material(text, {}, true);
    if (!file.ok()) return {};
    std::erase_if(file.primitives, [](const formats::ShapeMaterialEntry& entry) { return !entry.material; });
    for (auto& entry : file.primitives) entry.patch = {};
    return file.empty() ? std::string() : formats::write_shape_material(file);
}

} // namespace openrts::project
