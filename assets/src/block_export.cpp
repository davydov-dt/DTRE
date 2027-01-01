// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Blocks as a model file of their own (docs/editor.md, "Blocks": "Save as a
// model"): a GLB as another program would write it, so that the project's
// import makes a model of it like of any other.

#include <openrts/assets/block_model.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstring>

#include <openrts/core/json5.hpp>
#include <openrts/formats/png_file.hpp>

namespace openrts::assets {

std::string block_material_name(const std::string_view material) {
    constexpr std::string_view suffix = ".material.json5";
    if (material.empty()) return "plain";
    return std::string(material.ends_with(suffix) ? material.substr(0, material.size() - suffix.size()) : material);
}

std::string block_model_glb(const std::span<const BlockPart> parts, const std::string& name,
                            const std::function<std::optional<formats::MaterialPatch>(const std::string& material)>& look) {
    std::string bin, accessors, views, primitives, materials, images;
    std::size_t view_count = 0, accessor_count = 0, material_count = 0;
    const auto put = [&](const auto value) {
        char raw[sizeof value];
        std::memcpy(raw, &value, sizeof value);
        bin.append(raw, sizeof value);
    };
    const auto view = [&](const std::size_t from) {
        while (bin.size() % 4) bin.push_back('\0');
        views += (views.empty() ? "" : ",") + std::string("{\"buffer\":0,\"byteOffset\":") + std::to_string(from) + ",\"byteLength\":" + std::to_string(bin.size() - from) + "}";
        return view_count++;
    };
    const auto accessor = [&](const std::size_t in, const char* type, const int component, const std::size_t count, const std::string& more = {}) {
        accessors += (accessors.empty() ? "" : ",") + std::string("{\"bufferView\":") + std::to_string(in) + ",\"componentType\":" + std::to_string(component) + ",\"count\":"
                     + std::to_string(count) + ",\"type\":\"" + type + "\"" + more + "}";
        return accessor_count++;
    };
    const auto three = [](const std::array<float, 3>& v) {
        std::string out = "[";
        for (int k = 0; k < 3; ++k) out += (k ? "," : "") + core::json5::number(v[k], true);
        return out + "]";
    };
    for (const auto& part : parts) {
        if (part.indices.empty()) continue;
        // glTF's axes are right-handed: its z is turned round, the corners with it.
        std::array<float, 3> low{FLT_MAX, FLT_MAX, FLT_MAX}, high{-FLT_MAX, -FLT_MAX, -FLT_MAX};
        auto from = bin.size();
        for (const auto& v : part.vertices)
            for (int k = 0; k < 3; ++k) {
                const float value = k == 2 ? -v.position[k] : v.position[k];
                low[k] = (std::min)(low[k], value);
                high[k] = (std::max)(high[k], value);
                put(value);
            }
        const auto position = accessor(view(from), "VEC3", 5126, part.vertices.size(), ",\"min\":" + three(low) + ",\"max\":" + three(high));
        from = bin.size();
        for (const auto& v : part.vertices)
            for (int k = 0; k < 3; ++k) put(k == 2 ? -v.normal[k] : v.normal[k]);
        const auto normal = accessor(view(from), "VEC3", 5126, part.vertices.size());
        from = bin.size();
        for (const auto& v : part.vertices)
            for (int k = 0; k < 2; ++k) put(v.uv[k]);
        const auto uv = accessor(view(from), "VEC2", 5126, part.vertices.size());
        from = bin.size();
        for (std::size_t i = 0; i + 2 < part.indices.size(); i += 3)
            for (const std::size_t k : {i, i + 2, i + 1}) put(part.indices[k]);
        const auto indices = accessor(view(from), "SCALAR", 5125, part.indices.size() / 3 * 3);

        // The project's material is named beside the model (its own colour and
        // glass for other programs); a plain face carries its picture.
        const auto own = part.material.empty() || !look ? std::nullopt : look(part.material);
        std::string surface;
        if (part.material.empty()) {
            const auto& picture = *plain_block_picture();
            from = bin.size();
            bin += formats::encode_png(picture.width, picture.height, picture.pixels);
            const auto at = view(from);
            images = "{\"name\":\"plain\",\"mimeType\":\"image/png\",\"bufferView\":" + std::to_string(at) + "}";
            surface = "\"baseColorTexture\":{\"index\":0},\"metallicFactor\":0,\"roughnessFactor\":0.9";
        } else {
            const auto colour = own && own->base_color_factor ? *own->base_color_factor : std::array<float, 4>{0.7f, 0.7f, 0.7f, 1.0f};
            surface = "\"baseColorFactor\":[";
            for (int k = 0; k < 4; ++k) surface += (k ? "," : "") + core::json5::number(colour[k], true);
            surface += "],\"metallicFactor\":" + core::json5::number(own ? own->metallic.value_or(0.0f) : 0.0f, true)
                       + ",\"roughnessFactor\":" + core::json5::number(own ? own->roughness.value_or(0.8f) : 0.8f, true);
        }
        std::string alpha;
        if (own && own->alpha_mode == formats::AlphaMode::blend) alpha = ",\"alphaMode\":\"BLEND\"";
        if (own && own->alpha_mode == formats::AlphaMode::mask) alpha = ",\"alphaMode\":\"MASK\"";
        materials += (materials.empty() ? "" : ",") + std::string("{\"name\":") + core::json5::quote(block_material_name(part.material)) + ",\"pbrMetallicRoughness\":{" + surface + "}" + alpha + "}";
        primitives += (primitives.empty() ? "" : ",") + std::string("{\"attributes\":{\"POSITION\":") + std::to_string(position) + ",\"NORMAL\":" + std::to_string(normal)
                      + ",\"TEXCOORD_0\":" + std::to_string(uv) + "},\"indices\":" + std::to_string(indices) + ",\"material\":" + std::to_string(material_count++) + "}";
    }
    if (primitives.empty()) return {};
    std::string json = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"openRTS\"},\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0,\"name\":" + core::json5::quote(name)
                       + "}],\"meshes\":[{\"name\":" + core::json5::quote(name) + ",\"primitives\":[" + primitives + "]}],\"materials\":[" + materials + "],"
                       + (images.empty() ? std::string() : "\"textures\":[{\"source\":0,\"sampler\":0}],\"samplers\":[{\"wrapS\":10497,\"wrapT\":10497}],\"images\":[" + images + "],")
                       + "\"accessors\":[" + accessors + "],\"bufferViews\":[" + views + "],\"buffers\":[{\"byteLength\":" + std::to_string(bin.size()) + "}]}";
    while (json.size() % 4) json.push_back(' ');
    std::string out = "glTF";
    const auto number = [&](const std::uint32_t value) {
        for (int k = 0; k < 4; ++k) out.push_back(static_cast<char>(value >> (8 * k) & 0xFFu));
    };
    number(2);
    number(static_cast<std::uint32_t>(12 + 8 + json.size() + 8 + bin.size()));
    number(static_cast<std::uint32_t>(json.size()));
    out += "JSON" + json;
    number(static_cast<std::uint32_t>(bin.size()));
    out += std::string("BIN\0", 4) + bin;
    return out;
}

} // namespace openrts::assets
