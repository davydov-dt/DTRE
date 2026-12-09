// The glTF importer (docs/editor.md 3.1, assets/gltf_import.hpp): a small
// glTF made here (no outside files) read as openRTS's model: the axes turned
// to MSTS's, the winding reversed, a distance level by its node's name, the
// metallic-roughness material as the model's PBR layer, a double-sided one's
// back, an embedded JPEG, a rotation animation; the model through the .orc
// container and back with its PBR layer.

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include <openrts/assets/container.hpp>
#include <openrts/assets/gltf_import.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/assets/thumbnail.hpp>
#include <openrts/formats/png_file.hpp>

using namespace openrts;

namespace {

int failures = 0;

void check(const bool condition, const std::string& message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
}

bool near(const float a, const float b, const float within = 1e-4f) {
    return std::fabs(a - b) <= within;
}

[[maybe_unused]] std::string base64(const std::string& bytes) {
    static constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    std::size_t i = 0;
    for (; i + 2 < bytes.size(); i += 3) {
        const auto v = static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i])) << 16
            | static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i + 1])) << 8 | static_cast<unsigned char>(bytes[i + 2]);
        out += table[v >> 18 & 63];
        out += table[v >> 12 & 63];
        out += table[v >> 6 & 63];
        out += table[v & 63];
    }
    if (i < bytes.size()) {
        auto v = static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i])) << 16;
        if (i + 1 < bytes.size()) v |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i + 1])) << 8;
        out += table[v >> 18 & 63];
        out += table[v >> 12 & 63];
        out += i + 1 < bytes.size() ? table[v >> 6 & 63] : '=';
        out += '=';
    }
    return out;
}

template <class T> void append(std::string& buffer, const std::vector<T>& values) {
    buffer.append(reinterpret_cast<const char*>(values.data()), values.size() * sizeof(T));
}

// A 2 x 2 JPEG, every pixel (200, 30, 40).
constexpr const char* jpeg_base64 =
    "/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAIBAQEBAQIBAQECAgICAgQDAgICAgUEBAMEBgUGBgYFBgYGBwkIBgcJBwYGCAsICQoKCgoKBggLDAsKDAkKCgr/2wBDAQICAgIC"
    "AgUDAwUKBwYHCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgr/wAARCAACAAIDASIAAhEBAxEB/8QAHwAAAQUBAQEBAQEAAAAAAAAA"
    "AAECAwQFBgcICQoL/8QAtRAAAgEDAwIEAwUFBAQAAAF9AQIDAAQRBRIhMUEGE1FhByJxFDKBkaEII0KxwRVS0fAkM2JyggkKFhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpT"
    "VFVWV1hZWmNkZWZnaGlqc3R1dnd4eXqDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5usLDxMXGx8jJytLT1NXW19jZ2uHi4+Tl5ufo6erx8vP09fb3+Pn6/8QA"
    "HwEAAwEBAQEBAQEBAQAAAAAAAAECAwQFBgcICQoL/8QAtREAAgECBAQDBAcFBAQAAQJ3AAECAxEEBSExBhJBUQdhcRMiMoEIFEKRobHBCSMzUvAVYnLRChYkNOEl8RcYGRom"
    "JygpKjU2Nzg5OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3eHl6goOEhYaHiImKkpOUlZaXmJmaoqOkpaanqKmqsrO0tba3uLm6wsPExcbHyMnK0tPU1dbX2Nna4uPk"
    "5ebn6Onq8vP09fb3+Pn6/9oADAMBAAIRAxEAPwD5Hooor8fP9UD/2Q==";

// The buffer ("model.bin"): a quad's positions and uvs, its indices, an
// animation's times and rotations (four-byte aligned).
std::string make_bin() {
    std::string buffer;
    append(buffer, std::vector<float>{0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 2}); // 0: 48 bytes
    append(buffer, std::vector<float>{0, 0, 1, 0, 1, 1, 0, 1});             // 48: 32
    append(buffer, std::vector<std::uint16_t>{0, 1, 2, 0, 2, 3});           // 80: 12
    append(buffer, std::vector<float>{0.0f, 1.0f});                         // 92: 8
    append(buffer, std::vector<float>{0, 0, 0, 1, 0, 0.70710678f, 0, 0.70710678f}); // 100: 32
    return buffer;
}

std::string make_gltf() {
    const std::string json = std::string(R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [
    {"name": "Root", "translation": [0, 0, 5], "children": [1]},
    {"name": "Part_LOD1", "mesh": 0}
  ],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "TEXCOORD_0": 1}, "indices": 2, "material": 0}]}],
  "materials": [{
    "name": "Paint",
    "pbrMetallicRoughness": {"baseColorFactor": [0.5, 0.25, 1, 1], "metallicFactor": 0.3, "roughnessFactor": 0.7, "baseColorTexture": {"index": 0}},
    "normalTexture": {"index": 1, "scale": 0.5},
    "alphaMode": "MASK", "alphaCutoff": 0.4, "doubleSided": true
  }],
  "textures": [{"source": 0}, {"source": 1}],
  "images": [{"uri": "paint%20one.png"}, {"uri": "data:image/jpeg;base64,)") +
                             jpeg_base64 + R"("}],
  "animations": [{"channels": [{"sampler": 0, "target": {"node": 1, "path": "rotation"}}],
                  "samplers": [{"input": 3, "output": 4, "interpolation": "LINEAR"}]}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 2]},
    {"bufferView": 1, "componentType": 5126, "count": 4, "type": "VEC2"},
    {"bufferView": 2, "componentType": 5123, "count": 6, "type": "SCALAR"},
    {"bufferView": 3, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [0], "max": [1]},
    {"bufferView": 4, "componentType": 5126, "count": 2, "type": "VEC4"}
  ],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 48},
    {"buffer": 0, "byteOffset": 48, "byteLength": 32},
    {"buffer": 0, "byteOffset": 80, "byteLength": 12},
    {"buffer": 0, "byteOffset": 92, "byteLength": 8},
    {"buffer": 0, "byteOffset": 100, "byteLength": 32}
  ],
  "buffers": [{"byteLength": 132, "uri": "model.bin"}]
})";
    return json;
}

} // namespace

int main() {
    const auto json = make_gltf();
    const std::string bin = make_bin();
    std::vector<std::string> asked;
    const auto imported = assets::import_gltf(json, "model.gltf", [&](const std::string_view uri) -> std::optional<std::string> {
        asked.emplace_back(uri);
        if (uri == "model.bin") return bin;
        return std::nullopt;
    });
    const auto& m = imported.model;
    check(m.ok(), "the glTF is read: " + m.error);
    check(asked.size() == 1 && asked.front() == "model.bin", "its buffer is read through the reader");
    check(m.origin.importer == "gltf" && m.origin.importer_version == assets::gltf_importer_version, "its importer");

    // The nodes: parents first, names kept, Z mirrored.
    check(m.nodes.size() == 2 && m.parents.size() == 2, "two nodes");
    if (m.nodes.size() == 2) {
        check(m.nodes[0].name == "Root" && m.nodes[1].name == "Part_LOD1", "the nodes' names");
        check(m.parents[0] == -1 && m.parents[1] == 0, "the nodes' parents");
        check(near(m.nodes[0].values[9], 0) && near(m.nodes[0].values[10], 0) && near(m.nodes[0].values[11], -5), "the root's translation mirrored");
        check(near(m.nodes[0].values[0], 1) && near(m.nodes[0].values[4], 1) && near(m.nodes[0].values[8], 1), "the root's rotation none");
    }

    // The geometry: four vertices and their double-sided back.
    check(m.vertices.size() == 8, "the quad's vertices and its back's: " + std::to_string(m.vertices.size()));
    if (m.vertices.size() == 8) {
        check(near(m.vertices[3].position[2], -2.0f), "z mirrored");
        check(near(m.vertices[1].uv[0], 1.0f) && near(m.vertices[3].uv[1], 1.0f), "the uvs");
        check(m.vertices[0].colour1 == 0xFFFFFFFFu, "white without COLOR_0");
        // No normals: from the faces, toward the viewer of the front.
        check(std::fabs(m.vertices[0].normal[0]) + std::fabs(m.vertices[0].normal[1]) + std::fabs(m.vertices[0].normal[2]) > 0.5f, "normals made");
        check(near(m.vertices[4].normal[2], -m.vertices[0].normal[2]), "the back's normals turned over");
    }
    check(m.indices.size() == 12, "the front's and the back's triangles");
    if (m.indices.size() == 12) {
        check(m.indices[0] == 0 && m.indices[1] == 2 && m.indices[2] == 1, "the winding reversed");
        check(m.indices[6] == 4 && m.indices[7] == 5 && m.indices[8] == 6, "the back wound the other way on its own vertices");
    }

    // A distance level by the node's name.
    check(m.draws.size() == 2, "two draws (front, back)");
    for (const auto& draw : m.draws) check(draw.level == 1 && draw.node == 1 && draw.material == 0, "a draw at level 1 on Part_LOD1");
    check(m.level_distances.size() == 2 && near(m.level_distances[0], 100.0f) && m.level_distances[1] >= 10000.0f,
          "level distances: 100 m, the last never cut off");

    // The bounds in the model's space (the root's translation).
    check(near(m.bounds_low[2], -7.0f) && near(m.bounds_high[2], -5.0f), "the bounds through the nodes");

    // The material and its PBR layer.
    check(m.materials.size() == 1 && m.material_patches.size() == 1, "one material");
    if (m.materials.size() == 1 && m.material_patches.size() == 1) {
        const auto& material = m.materials[0];
        check(material.name == "Paint" && material.shader == "TexDiff" && material.alpha_test == 1 && material.texture_count == 1, "the drawn material");
        check(m.images.size() == 1 && m.images[0] == "paint one.png", "the base colour's image, its URI decoded");
        const auto& patch = m.material_patches[0];
        check(patch.base_color_factor && near((*patch.base_color_factor)[1], 0.25f), "the base colour factor");
        check(patch.metallic && near(*patch.metallic, 0.3f) && patch.roughness && near(*patch.roughness, 0.7f), "metallic and roughness");
        check(patch.alpha_mode == formats::AlphaMode::mask && patch.alpha_cutoff && near(*patch.alpha_cutoff, 0.4f), "the alpha mode and cut-off");
        check(patch.normal && patch.normal->path == "model.gltf.image0.jpg" && patch.normal->from.empty(), "the normal map: the embedded image");
        check(patch.normal_strength && near(*patch.normal_strength, 0.5f), "the normal map's strength");
        check(patch.double_sided == true, "double-sided");
    }

    // The embedded JPEG.
    check(imported.embedded.size() == 1, "one embedded image");
    if (imported.embedded.size() == 1) {
        const auto& image = imported.embedded[0];
        check(image.name == "model.gltf.image0.jpg" && image.extension == ".jpg", "its name and kind");
        const auto decoded = formats::decode_jpeg(image.bytes);
        check(decoded.ok() && decoded.image->width == 2 && decoded.image->height == 2, "the JPEG decodes: " + decoded.error);
        if (decoded.ok()) {
            const auto& p = decoded.image->pixels;
            check(std::abs(p[0] - 200) < 12 && std::abs(p[1] - 30) < 12 && std::abs(p[2] - 40) < 12 && p[3] == 255, "the JPEG's colour");
        }
        const auto texture = assets::import_image(image.bytes, ".jpg");
        check(texture.ok() && texture.image.width == 2, "a .jpg imported as a texture");
    }

    // The animation: 30 frames a second, the rotation's conjugate mirrored.
    check(m.animations.size() == 1, "one animation");
    if (m.animations.size() == 1) {
        const auto& a = m.animations[0];
        check(a.frame_rate == 30 && a.frame_count == 31, "frames: 30 a second, 31 of them");
        check(a.nodes.size() == 1 && a.nodes[0].matrix_index == 1 && a.nodes[0].name == "Part_LOD1", "the animated node");
        if (a.nodes.size() == 1 && a.nodes[0].rotations.size() == 2) {
            const auto& key = a.nodes[0].rotations[1];
            check(key.frame == 30, "the second key at frame 30");
            check(near(key.value[0], 0.0f) && near(key.value[1], 0.70710678f) && near(key.value[2], 0.0f) && near(key.value[3], 0.70710678f),
                  "a quarter turn about Y kept as MSTS keeps it");
        } else {
            check(false, "two rotation keys");
        }
    }

    // Through the container and back, its PBR layer with it.
    {
        std::string error;
        const auto bytes = assets::write_container(assets::model_container(m));
        const auto c = assets::read_container(bytes, error);
        check(c.has_value(), "the container reads: " + error);
        if (c) {
            const auto back = assets::model_from_container(*c, error);
            check(back.has_value() && back->ok(), "the model reads back: " + error);
            if (back) {
                check(back->material_patches == m.material_patches, "the PBR layer kept");
                check(back->vertices.size() == m.vertices.size() && back->draws.size() == m.draws.size(), "the geometry kept");
                check(back->origin.importer == "gltf", "the importer kept");
            }
        }
    }

    // Its thumbnail (the Assets window's): the quad drawn in the middle,
    // the corners left clear; an image fitted.
    {
        const std::vector<std::uint8_t> red{200, 30, 40, 255, 200, 30, 40, 255, 200, 30, 40, 255, 200, 30, 40, 255};
        const std::vector<assets::ThumbnailTexture> images(m.images.size(), assets::ThumbnailTexture{.width = 2, .height = 2, .pixels = red.data()});
        const auto picture = assets::model_thumbnail(m, images, 64);
        check(picture.size() == 64u * 64u * 4u, "a 64 x 64 picture");
        if (picture.size() == 64u * 64u * 4u) {
            const auto* middle = picture.data() + (32u * 64u + 32u) * 4u;
            check(middle[3] == 255 && middle[0] > middle[1] && middle[0] > middle[2], "its middle the quad's red, lit");
            check(picture[3] == 0, "its corner clear");
        }
        const auto fitted = assets::image_thumbnail({.width = 2, .height = 1, .pixels = red.data()}, 32);
        check(fitted.size() == 32u * 32u * 4u && fitted[(16u * 32u + 16u) * 4u] == 200 && fitted[3] == 0, "an image fitted, its sides kept");
    }

    // Not a glTF; an extension it cannot draw.
    check(!assets::import_gltf("not json", "x.gltf", {}).model.ok(), "a broken file refused");
    check(!assets::import_gltf(R"({"asset": {"version": "2.0"}, "extensionsRequired": ["KHR_draco_mesh_compression"], "extensionsUsed": ["KHR_draco_mesh_compression"]})",
                               "x.gltf", {})
               .model.ok(),
          "a Draco file refused");
    // A material without a base colour texture: an image of its colour
    // (RTS draws a primitive without a texture black).
    {
        auto plain_json = json;
        const std::string textured = R"(, "baseColorTexture": {"index": 0})";
        plain_json.replace(plain_json.find(textured), textured.size(), "");
        const auto plain = assets::import_gltf(plain_json, "model.gltf", [&](std::string_view) -> std::optional<std::string> { return bin; });
        check(plain.model.ok() && plain.model.images.size() == 1 && plain.model.images[0] == "model.gltf.colour0.png", "the colour's image drawn");
        check(plain.model.material_patches.size() == 1 && !plain.model.material_patches[0].base_color_factor, "the factor not again");
        bool found = false;
        for (const auto& image : plain.embedded) {
            if (image.name != "model.gltf.colour0.png") continue;
            found = true;
            const auto decoded = formats::decode_png(image.bytes);
            check(decoded.ok() && decoded.image->pixels.size() >= 4 && decoded.image->pixels[0] == 188 && decoded.image->pixels[1] == 137
                      && decoded.image->pixels[2] == 255 && decoded.image->pixels[3] == 255,
                  "the colour in sRGB");
        }
        check(found, "the colour's image carried");
    }

    // No mirroring asked: the axes as they are.
    {
        assets::GltfImportOptions options;
        options.mirror_z = false;
        options.scale = 2.0f;
        const auto plain = assets::import_gltf(json, "model.gltf", [&](std::string_view) -> std::optional<std::string> { return bin; }, options);
        check(plain.model.ok() && plain.model.vertices.size() >= 4 && near(plain.model.vertices[3].position[2], 4.0f), "unmirrored and scaled");
        check(plain.model.indices.size() >= 3 && plain.model.indices[1] == 1, "the winding as written");
    }

    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "gltf import: ok\n";
    return 0;
}
