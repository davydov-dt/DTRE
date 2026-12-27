// The glTF importer (docs/editor.md 3.1, assets/gltf_import.hpp): a small
// glTF made here (no outside files) read as openRTS's model: the axes turned
// to MSTS's, the winding reversed, a distance level by its node's name, the
// metallic-roughness material as the model's PBR layer, a double-sided one's
// back, an embedded JPEG, a rotation animation; the model through the .orc
// container and back with its PBR layer; the files a .gltf names. (Spoilt
// files: tests/model_import_test.cpp.)

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <openrts/assets/container.hpp>
#include <openrts/assets/gltf_import.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/assets/thumbnail.hpp>
#include <openrts/formats/png_file.hpp>

#include "test_temp.hpp"

using namespace openrts;

namespace {

int failures = 0;

void check(const bool condition, const std::string& message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
}

std::size_t largest = 0; // the most memory asked for at once

} // namespace

void* operator new(const std::size_t size) {
    largest = (std::max)(largest, size);
    if (void* const memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* const memory) noexcept { std::free(memory); }
void operator delete(void* const memory, std::size_t) noexcept { std::free(memory); }

namespace {

bool near(const float a, const float b, const float within = 1e-4f) {
    return std::fabs(a - b) <= within;
}

std::string base64(const std::string& bytes) {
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

// --- more of the format, each case a small file made here ----------------------

// A glTF put together piece by piece: numbers appended to its one buffer.
struct Made {
    std::string bin, accessors, views, rest;
    int count = 0;
    template <class T> int add(const std::vector<T>& values, const int component, const char* type, const std::size_t each, const std::string& more = {}) {
        while (bin.size() % 4) bin += '\0';
        views += (count ? "," : "") + std::string(R"({"buffer":0,"byteOffset":)") + std::to_string(bin.size()) + R"(,"byteLength":)" + std::to_string(values.size() * sizeof(T)) + "}";
        accessors += (count ? "," : "") + std::string(R"({"bufferView":)") + std::to_string(count) + R"(,"componentType":)" + std::to_string(component) + R"(,"count":)"
            + std::to_string(values.size() / each) + R"(,"type":")" + type + "\"" + more + "}";
        append(bin, values);
        return count++;
    }
    int points(const std::vector<float>& p) { return add(p, 5126, "VEC3", 3, R"(,"min":[-9,-9,-9],"max":[9,9,9])"); }
    int pairs(const std::vector<float>& p) { return add(p, 5126, "VEC2", 2); }
    int turns(const std::vector<float>& p) { return add(p, 5126, "VEC4", 4); }
    int times(const std::vector<float>& p) { return add(p, 5126, "SCALAR", 1, R"(,"min":[0],"max":[9])"); }
    int indices(const std::vector<std::uint16_t>& p) { return add(p, 5123, "SCALAR", 1); }
    [[nodiscard]] std::string text() const {
        return R"({"asset":{"version":"2.0"},)" + rest + R"(,"accessors":[)" + accessors + R"(],"bufferViews":[)" + views + R"(],"buffers":[{"byteLength":)"
            + std::to_string(bin.size()) + R"(,"uri":"data:application/octet-stream;base64,)" + base64(bin) + "\"}]}";
    }
};

assets::GltfImport take(const std::string& text, const assets::GltfImportOptions& options = {}) { return assets::import_gltf(text, "made.gltf", {}, options); }
assets::GltfImport take(const Made& made, const assets::GltfImportOptions& options = {}) { return take(made.text(), options); }

bool says(const assets::GltfImport& import, const assets::ImportText text) {
    return std::any_of(import.warnings.begin(), import.warnings.end(), [&](const auto& w) { return w.text == text; });
}

// Every triangle's front is where its vertices' normals point (MSTS's:
// clockwise in left-handed axes).
bool facing(const assets::Model& m) {
    for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const auto &a = m.vertices[m.indices[i]], &b = m.vertices[m.indices[i + 1]], &c = m.vertices[m.indices[i + 2]];
        const float u[3]{b.position[0] - a.position[0], b.position[1] - a.position[1], b.position[2] - a.position[2]};
        const float w[3]{c.position[0] - a.position[0], c.position[1] - a.position[1], c.position[2] - a.position[2]};
        const float n[3]{u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
        if (!(n[0] * a.normal[0] + n[1] * a.normal[1] + n[2] * a.normal[2] > 0.0f)) return false;
    }
    return true;
}

// A unit wall facing glTF's viewer (+z): its four corners.
const std::vector<float> wall{0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0};
const std::vector<float> wall_normals{0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
const std::vector<float> wall_uv{0, 1, 1, 1, 1, 0, 0, 0};

Made wall_with(const std::string& nodes, const std::string& more = {}) {
    Made made;
    const int p = made.points(wall), n = made.add(wall_normals, 5126, "VEC3", 3), t = made.pairs(wall_uv), i = made.indices({0, 1, 2, 0, 2, 3});
    made.rest = R"("scene":0,"scenes":[{"nodes":[0]}],"nodes":[)" + nodes + R"(],"meshes":[{"primitives":[{"attributes":{"POSITION":)" + std::to_string(p) + R"(,"NORMAL":)"
        + std::to_string(n) + R"(,"TEXCOORD_0":)" + std::to_string(t) + R"(},"indices":)" + std::to_string(i) + (more.find("materials") != std::string::npos ? R"(,"material":0)" : "")
        + "}]}]" + more;
    return made;
}

void nodes_checks() {
    // Names with JSON's escapes, as Blender writes every letter past ASCII.
    {
        const auto named = take(wall_with(R"({"name":"\u041a\u0443\u0437\u043e\u0432 \"\u0410\" \ud83d\ude82","mesh":0})"));
        check(named.ok() && named.model.nodes[0].name == "Кузов \"А\" \xF0\x9F\x9A\x82", "a name's escapes undone: " + (named.ok() ? named.model.nodes[0].name : named.model.error));
    }
    // A stretched parent, a mirrored node: only turns and moves are left in
    // the matrices, the rest is in the vertices, the fronts still fronts.
    {
        const auto import = take(wall_with(R"({"name":"tall","scale":[1,1,3],"translation":[5,0,0],"children":[1,2]},{"name":"part","mesh":0,"rotation":[0,0.70710678,0,0.70710678]},{"name":"mirror","mesh":0,"scale":[-1,1,1]})"));
        const auto& m = import.model;
        check(import.ok() && m.nodes.size() == 3 && m.draws.size() == 2, "a stretched parent: " + m.error);
        if (import.ok() && m.draws.size() == 2) {
            for (const auto& node : m.nodes)
                for (int row = 0; row < 3; ++row) {
                    const auto* v = node.values + row * 3;
                    check(near(v[0] * v[0] + v[1] * v[1] + v[2] * v[2], 1.0f), "a matrix that only turns: " + node.name);
                }
            check(facing(m), "the fronts kept, mirrored too");
            // The part, turned a quarter about y, goes along z: three times as long there.
            check(near(m.bounds_low[0], 4.0f) && near(m.bounds_high[0], 5.0f) && near(m.bounds_low[2], 0.0f) && near(m.bounds_high[2], 3.0f) && near(m.bounds_high[1], 1.0f),
                  "its bounds: " + std::to_string(m.bounds_low[0]) + " .. " + std::to_string(m.bounds_high[2]));
        }
    }
    // A wheel its author turned: it stands along the axes here, its axle x.
    {
        Made made;
        // A disc about z, 0.5 in radius, as a fan of eight.
        std::vector<float> rim{0, 0, 0};
        for (int k = 0; k <= 8; ++k) rim.insert(rim.end(), {0.5f * std::cos(k * 0.78539816f), 0.5f * std::sin(k * 0.78539816f), 0.05f});
        const int p = made.points(rim);
        made.rest = R"("scenes":[{"nodes":[0]}],"nodes":[{"name":"MAIN","children":[1]},{"name":"WHEELS11","mesh":0,"translation":[0,0.5,2],"rotation":[0,0.70710678,0,0.70710678]}],
            "meshes":[{"primitives":[{"mode":6,"attributes":{"POSITION":)" + std::to_string(p) + "}}]}]";
        const auto import = take(made);
        const auto& m = import.model;
        check(import.ok() && m.indices.size() == 24 && facing(m), "a fan of eight triangles: " + m.error + " " + std::to_string(m.indices.size()));
        check(m.nodes.size() == 2 && near(m.nodes[1].values[0], 1) && near(m.nodes[1].values[8], 1) && near(m.nodes[1].values[10], 0.5f) && near(m.nodes[1].values[11], -2), "the wheel's node straight");
        check(m.wheels.size() == 2 && m.wheels[1].drawn() && near(m.wheels[1].low, 0.0f) && near(m.wheels[1].high, 1.0f), "the wheel measured");
    }
    // Z up told by the settings; another unit; on the ground.
    {
        const auto import = take(wall_with(R"({"mesh":0,"translation":[0,0,50]})"), {.unit = 0.01f, .up = assets::UpAxis::z, .on_ground = true});
        const auto& m = import.model;
        check(import.ok() && near(m.bounds_low[0], -0.005f) && near(m.bounds_low[1], 0.0f) && near(m.bounds_high[1], 0.0f) && near(m.bounds_high[2], 0.005f) && facing(m), "centimetres, z up, on the ground");
    }
}

void surface_checks() {
    // Two ways of laying the textures: the base colour's shifted, turned and
    // stretched, the normal map's plain; each by its own uv set.
    {
        const auto import = take(wall_with(R"({"mesh":0})", R"(,"materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0,"extensions":{"KHR_texture_transform":{"offset":[0.25,0.5],"rotation":1.5707963,"scale":[2,4]}}}},
            "normalTexture":{"index":0},"occlusionTexture":{"index":0,"texCoord":0}}],"textures":[{"source":0}],"images":[{"uri":"a.png"}],"extensionsUsed":["KHR_texture_transform"],"extensionsRequired":["KHR_texture_transform"])"));
        const auto& m = import.model;
        check(import.ok() && m.second_uv && m.material_patches.size() == 1, "a texture laid its own way: " + m.error);
        if (import.ok() && m.vertices.size() == 4) {
            // (1, 1): turned a quarter, u = 4·v + 0.25, v = -2·u + 0.5.
            check(near(m.vertices[1].uv[0], 4.25f) && near(m.vertices[1].uv[1], -1.5f), "shifted, turned, stretched: " + std::to_string(m.vertices[1].uv[0]) + " " + std::to_string(m.vertices[1].uv[1]));
            check(near(m.vertices[1].uv2[0], 1.0f) && near(m.vertices[1].uv2[1], 1.0f), "the second plain");
            check(m.material_patches[0].normal && m.material_patches[0].normal->uv == 1 && m.material_patches[0].ao_map && m.material_patches[0].ao_map->uv == 1, "the plain maps by the second");
        }
        // Built and read back: by the second still.
        std::string error;
        const auto c = assets::read_container(assets::write_container(assets::model_container(m)), error);
        const auto back = c ? assets::model_from_container(*c, error) : std::nullopt;
        check(back && back->material_patches == m.material_patches && back->second_uv, "their uv sets kept when built: " + error);
    }
    // Glass by its transmission; the older colour and gloss.
    {
        const auto glass = take(wall_with(R"({"mesh":0})", R"(,"materials":[{"pbrMetallicRoughness":{"baseColorFactor":[0.5,0.5,0.5,1]},"extensions":{"KHR_materials_transmission":{"transmissionFactor":1}}}],"extensionsUsed":["KHR_materials_transmission"])"));
        check(glass.ok() && glass.model.materials[0].shader == "BlendATexDiff" && glass.model.material_patches[0].alpha_mode == formats::AlphaMode::blend, "glass seen through");
        const auto older = take(wall_with(R"({"mesh":0})", R"(,"materials":[{"extensions":{"KHR_materials_pbrSpecularGlossiness":{"diffuseFactor":[1,0,0,1],"glossinessFactor":0.75}}}],"extensionsUsed":["KHR_materials_pbrSpecularGlossiness"],"extensionsRequired":["KHR_materials_pbrSpecularGlossiness"])"));
        check(older.ok() && near(older.model.material_patches[0].roughness.value_or(0), 0.25f) && older.embedded.size() == 1, "the older colour and gloss: " + older.model.error);
        const auto decoded = older.embedded.empty() ? formats::PngDecodeResult{} : formats::decode_png(older.embedded[0].bytes);
        check(decoded.ok() && decoded.image->pixels[0] == 255 && decoded.image->pixels[1] == 0, "its red");
    }
    // Neither metal nor roughness said (glTF then has both at 1): matte, not
    // a metal black in the shade; said, or by a map, a metal it stays. A
    // number that is none is the one the format takes without it.
    {
        const auto metal = [](const std::string& more) {
            const auto import = take(wall_with(R"({"mesh":0})", R"(,"materials":[{"pbrMetallicRoughness":{"baseColorFactor":[0.5,0.5,0.5,1])" + more
                                                                 + R"(}}],"textures":[{"source":0}],"images":[{"uri":"a.png"}])"));
            return import.ok() ? import.model.material_patches[0] : formats::MaterialPatch{};
        };
        const auto unsaid = metal("");
        check(unsaid.metallic == 0.0f && unsaid.roughness == 1.0f, "metalness not said: matte");
        const auto steel = metal(R"(,"roughnessFactor":0.4)");
        check(steel.metallic == 1.0f && near(steel.roughness.value_or(0), 0.4f), "a metal by its roughness alone (Blender leaves the 1 out)");
        const auto mapped = metal(R"(,"metallicRoughnessTexture":{"index":0})");
        check(mapped.metallic == 1.0f && mapped.roughness == 1.0f && mapped.orm.has_value(), "a map's factors stay 1");
        const auto none = metal(R"(,"metallicFactor":nan,"roughnessFactor":nan)");
        check((none.metallic == 0.0f && none.roughness == 1.0f) || !none.metallic, "numbers that are none");
    }
    // An image that does not decode: said, its colour drawn.
    {
        const auto import = take(wall_with(R"({"mesh":0})", R"(,"materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"baseColorFactor":[0,0,1,1]}}],"textures":[{"source":0}],"images":[{"uri":"data:image/png;base64,iVBORw0KGgoAAAA="}])"));
        check(import.ok() && says(import, assets::ImportText::texture_unread) && import.model.images.size() == 1 && import.model.images[0] == "made.gltf.colour0.png", "a damaged image: the colour");
    }
}

void animation_checks() {
    // The root turns, its part moves by itself (two animations): a still
    // node over the root, both in the one animation openRTS plays.
    Made made = wall_with(R"({"name":"root","children":[1],"scale":[2,2,2]},{"name":"door","mesh":0,"translation":[1,0,0]})");
    // From Blender's frame 1 (1/30 s): a step, a curve.
    const float f = 1.0f / 30.0f;
    const int times = made.times({f, f + 1.0f});
    const int turn = made.turns({0, 0, 0, 1, 0, 0.70710678f, 0, 0.70710678f});
    const int step = made.add(std::vector<float>{1, 0, 0, 3, 0, 0}, 5126, "VEC3", 3);
    // Tangents, value, tangents of each key: at rest at both ends.
    const int curve = made.add(std::vector<float>{0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 0, 0, 0, 0}, 5126, "VEC3", 3);
    const auto animated = [&](const std::string& kind, const int values) {
        auto copy = made;
        copy.rest += R"(,"animations":[{"channels":[{"sampler":0,"target":{"node":0,"path":"rotation"}}],"samplers":[{"input":)" + std::to_string(times) + R"(,"output":)" + std::to_string(turn)
            + R"(}]},{"channels":[{"sampler":0,"target":{"node":1,"path":"translation"}}],"samplers":[{"input":)" + std::to_string(times) + R"(,"output":)" + std::to_string(values) + R"(,"interpolation":")" + kind + "\"}]}]";
        return take(copy);
    };
    const auto import = animated("STEP", step);
    const auto& m = import.model;
    check(import.ok() && m.nodes.size() == 3 && m.nodes[0].name == "MAIN" && m.parents == std::vector<std::int32_t>{-1, 0, 1}, "a still node over the root that turns: " + m.error);
    check(m.animations.size() == 1 && m.animations[0].nodes.size() == 2 && m.animations[0].frame_count == 31, "both in one animation, from its first key");
    if (m.animations.size() == 1 && m.animations[0].nodes.size() == 2) {
        const auto place = [&](const assets::Model& of, const float frame) { return assets::animate_node(of, 0, 2, frame).values[9]; };
        // The root is twice as big: a metre of its part is two.
        check(near(place(m, 0), 2) && near(place(m, 28), 2) && near(place(m, 30), 6), "a step held to the next key: " + std::to_string(place(m, 28)));
        const auto curved = animated("CUBICSPLINE", curve);
        check(curved.ok() && curved.model.animations.size() == 1, "a curve read: " + curved.model.error);
        if (curved.ok() && curved.model.animations.size() == 1) {
            const auto height = [&](const float frame) { return assets::animate_node(curved.model, 0, 2, frame).values[10]; };
            check(near(height(0), 0) && near(height(15), 2) && near(height(30), 4) && height(5) < 0.5f, "eased at both ends: " + std::to_string(height(15)) + " " + std::to_string(height(5)));
        }
    }
}

void broken_checks() {
    // A strip; numbers written over others (a sparse accessor); a face with
    // a vertex that is not there; an accessor past its buffer; no faces.
    Made strip;
    const int p = strip.points(wall);
    strip.rest = R"("scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"meshes":[{"primitives":[{"mode":5,"attributes":{"POSITION":)" + std::to_string(p) + "}}]}]";
    const auto stripped = take(strip);
    check(stripped.ok() && stripped.model.indices.size() == 6, "a strip of two triangles");
    if (stripped.ok()) {
        const auto& i = stripped.model.indices;
        const auto& v = stripped.model.vertices;
        // 0 1 2, then 2 1 3 turned to face the same way.
        check(i.size() == 6 && v[i[3]].normal[2] * v[i[0]].normal[2] >= 0.0f, "both face one way");
    }
    Made sparse;
    sparse.points(wall);
    const int where = sparse.indices({2, 3}), what = sparse.add(std::vector<float>{1, 5, 0, 0, 5, 0}, 5126, "VEC3", 3);
    sparse.rest = R"("scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":3},"indices":4}]}])";
    sparse.accessors += R"(,{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[0,0,0],"max":[1,5,0],"sparse":{"count":2,"indices":{"bufferView":)" + std::to_string(where)
        + R"(,"componentType":5123},"values":{"bufferView":)" + std::to_string(what) + "}}}";
    sparse.count = 4;
    while (sparse.bin.size() % 4) sparse.bin += '\0';
    sparse.views += R"(,{"buffer":0,"byteOffset":)" + std::to_string(sparse.bin.size()) + R"(,"byteLength":12})";
    sparse.accessors += R"(,{"bufferView":3,"componentType":5123,"count":6,"type":"SCALAR"})";
    append(sparse.bin, std::vector<std::uint16_t>{0, 1, 2, 0, 2, 3});
    const auto tall = take(sparse);
    check(tall.ok() && near(tall.model.bounds_high[1], 5.0f), "numbers written over others: " + tall.model.error);
    auto text = sparse.text();
    check(!take(text.replace(text.find(R"("sparse":{"count":2)"), 19, R"("sparse":{"count":9)")).ok(), "more of them than there are");

    Made wrong;
    const int points = wrong.points(wall), indices = wrong.indices({0, 1, 2, 0, 2, 9});
    wrong.rest = R"("scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":)" + std::to_string(points) + R"(},"indices":)" + std::to_string(indices) + "}]}]";
    const auto one = take(wrong);
    check(one.ok() && one.model.indices.size() == 3 && says(one, assets::ImportText::broken_faces), "a face without its vertex left out, and said");
    text = wrong.text();
    const auto past = take(text.replace(text.find(R"("count":4)"), 9, R"("count":4000000)"));
    check(!past.ok() && past.failure && past.failure->text == assets::ImportText::damaged, "vertices past the buffer: damaged");
    const auto none = take(R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{"name":"empty"}]})");
    check(!none.ok() && none.failure && none.failure->text == assets::ImportText::no_faces, "nothing to draw is an error");
    // A .bin shorter than its glTF says: cut short, not read past its end.
    {
        auto apart = wall_with(R"({"mesh":0})");
        auto json = apart.text();
        const auto at = json.find(R"(,"uri":"data:)");
        json = json.substr(0, at) + R"(,"uri":"wall.bin"}]})";
        const auto with = [&](const std::string& bytes) { return assets::import_gltf(json, "wall.gltf", [&](std::string_view) { return std::optional<std::string>(bytes); }); };
        check(with(apart.bin).ok() && with(apart.bin + "more").ok(), "a buffer in its own file");
        const auto half = with(apart.bin.substr(0, apart.bin.size() / 2));
        check(!half.ok() && half.failure && half.failure->text == assets::ImportText::cut_short, "half of it: cut short");
        const auto gone = assets::import_gltf(json, "wall.gltf", [](std::string_view) { return std::optional<std::string>(); });
        check(!gone.ok() && gone.failure && gone.failure->text == assets::ImportText::file_missing && gone.failure->values == std::vector<std::string>{"wall.bin"}, "none: which file is missing");
    }
    // A few hundred bytes that say there are millions behind them: refused,
    // or left out, at once, no memory taken for them.
    for (const std::string count : {"20000000", "4294967295", "1000000000000000"}) {
        const std::string many = R"("componentType":5126,"type":"VEC3","count":)" + count;
        largest = 0;
        const auto nothing = take(R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],"accessors":[{)" + many + "}]}");
        check(!nothing.ok() && nothing.failure && largest < (1u << 20), count + " points with nothing behind them: " + std::to_string(largest));
        Made thin;
        const int which = thin.indices({1}), value = thin.add(std::vector<float>{1, 1, 1}, 5126, "VEC3", 3);
        thin.accessors += ",{" + many + R"(,"sparse":{"count":1,"indices":{"bufferView":)" + std::to_string(which) + R"(,"componentType":5123},"values":{"bufferView":)" + std::to_string(value) + "}}}";
        thin.rest = R"("scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":2}}]}])";
        largest = 0;
        const auto written = take(thin);
        check(!written.ok() && written.failure && largest < (1u << 20), count + " points, one of them written: " + std::to_string(largest));
        auto moving = wall_with(R"({"mesh":0})");
        moving.accessors += R"(,{"componentType":5126,"type":"SCALAR","count":)" + count + "},{" + many + "}";
        moving.rest += R"(,"animations":[{"channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}],"samplers":[{"input":4,"output":5}]}])";
        largest = 0;
        const auto still = take(moving);
        check(still.ok() && still.model.animations.empty() && largest < (1u << 20), count + " keys with nothing behind them: " + std::to_string(largest));
    }
    // Sixty thousand nodes one in another: no fall.
    std::string deep = R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[)";
    for (int i = 0; i < 60000; ++i) deep += (i ? "," : "") + (i < 59999 ? R"({"children":[)" + std::to_string(i + 1) + "]}" : std::string("{}"));
    check(!take(deep + "]}").ok(), "a deep chain of nodes");
}

// A .glb in the VFS, not built: the image it carries is found under the
// name a build gives it and is its own, not black; and a built one of an
// older importer is still a model where its source is not there.
void vfs_checks() {
    namespace fs = std::filesystem;
    const auto folder = tests::test_temp_folder("openrts-gltf-test");
    fs::remove_all(folder);
    fs::create_directories(folder / "ROUTES" / "r" / "MODELS");
    const auto write = [&](const std::string& name, const std::string& bytes) { std::ofstream(folder / "ROUTES" / "r" / "MODELS" / name, std::ios::binary) << bytes; };
    std::vector<std::uint8_t> pixels;
    for (int i = 0; i < 16; ++i) pixels.insert(pixels.end(), {10, 200, 30, 255});
    const auto made = wall_with(R"({"mesh":0})", R"(,"materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}],"textures":[{"source":0}],"images":[{"uri":"data:image/png;base64,)"
                                                     + base64(formats::encode_png(4, 4, pixels)) + "\"}]");
    write("Sign.gltf", made.text());
    core::Vfs vfs;
    vfs.mount_directory(folder, {});
    vfs.build_index();
    const auto shape = *core::VirtualPath::parse("ROUTES/r/MODELS/Sign.gltf");
    const auto image = *core::VirtualPath::parse("ROUTES/r/MODELS/Sign.gltf.image0.png");
    const auto green = [&](const std::string& when) {
        const auto texture = assets::load_texture(vfs, image);
        check(assets::exists(vfs, image) && texture.ok() && texture.image.pixels.size() >= 4 && texture.image.pixels[1] == 200, "the image it carries, " + when + ": " + texture.error);
    };
    green("asked before the model");
    const auto loaded = assets::load_msts_shape(vfs, shape);
    check(loaded.model.ok() && loaded.model.images.size() == 1 && loaded.model.images[0] == "Sign.gltf.image0.png", "the model from the VFS: " + loaded.model.error);
    green("after it");
    check(!assets::exists(vfs, *core::VirtualPath::parse("ROUTES/r/MODELS/Sign.gltf.image7.png")), "one it does not carry");
    check(!assets::exists(vfs, *core::VirtualPath::parse("ROUTES/r/MODELS/other.gltf.image0.png")), "one of a model that is not there");

    auto older = loaded.model;
    older.origin.importer_version = assets::gltf_importer_version - 1;
    write("Older.gltf.orc", assets::write_container(assets::model_container(older)));
    static_cast<void>(vfs.rescan_all());
    const auto old = assets::load_msts_shape(vfs, *core::VirtualPath::parse("ROUTES/r/MODELS/Older.gltf"));
    check(old.model.ok() && old.from == assets::LoadedModel::From::built, "a built model of an older importer without its source: " + old.model.error);
    fs::remove_all(folder);
}

// The files a .gltf names, for who copies them with it: from its folder, a
// path of a disk or of another machine only told, whatever its letters.
void files_checks() {
    const auto named = [](const std::string& uri) {
        const auto files = assets::gltf_files(R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":1,"uri":")" + uri + R"("}],"bufferViews":[{"buffer":0,"byteLength":1}],"images":[{"uri":")" + uri
                                             + R"("},{"bufferView":0,"mimeType":"image/png"}]})");
        std::string out;
        for (const auto& f : files.files) out += f + "+";
        for (const auto& f : files.refused) out += f + "-";
        return out;
    };
    struct Case {
        std::string uri, want; // "+" a file to take, "-" one to tell of
    };
    for (const auto& c : {
             Case{"wall.bin", "wall.bin+"},
             Case{"maps/a%20b.png", "maps/a b.png+"},
             Case{"100%.png", "100%.png+"},
             Case{"Metal_50%.png", "Metal_50%.png+"},
             Case{"%", "%+"},
             Case{"%zz%4.bin", "%zz%4.bin+"},
             Case{"%C4%E2%E5%F0%FC.bin", "Дверь.bin+"},
             Case{"%D0%94%D0%B2%D0%B5%D1%80%D1%8C.bin", "Дверь.bin+"},
             Case{"\\u0414\\u0432\\u0435\\u0440\\u044c.bin", "Дверь.bin+"},
             Case{"\xFF\xFE.bin", "яю.bin+"},
             Case{"maps\\\\a.png", "maps/a.png+"},
             Case{"./maps/../a.png", "a.png+"},
             Case{"../maps/a.png", "../maps/a.png+"},
             Case{"//server/share/a.bin", "//server/share/a.bin-"},
             Case{"\\\\\\\\server\\\\share\\\\a.bin", "\\\\server\\share\\a.bin-"},
             Case{"%5C%5Cserver%5Cshare%5Ca.bin", "\\\\server\\share\\a.bin-"},
             Case{"%2F/server/share/a.bin", "//server/share/a.bin-"},
             Case{"\\u002f\\u002fserver/share/a.bin", "//server/share/a.bin-"},
             Case{"/a.bin", "/a.bin-"},
             Case{"C:/a.bin", "C:/a.bin-"},
             Case{"C:a.bin", "C:a.bin-"},
             Case{"file:///C:/a.bin", "file:///C:/a.bin-"},
             Case{"https://example.com/a.bin", "https://example.com/a.bin-"},
             Case{"maps/con.png", "maps/con.png-"},
             Case{"a.bin:stream", "a.bin:stream-"},
             Case{"maps/..", "maps/..-"},
             Case{"data:application/octet-stream;base64,AA==", ""},
             Case{"", ""},
         })
        check(named(c.uri) == c.want, "the files of a .gltf, " + c.uri + ": " + named(c.uri));
    check(assets::gltf_files("not a glTF").files.empty() && assets::gltf_files("").files.empty() && assets::gltf_files("{\"buffers\":[{\"uri\":").files.empty(), "of what is no glTF, none");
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

    // A distance level by the node's name, the only one: seen from near by too.
    check(m.draws.size() == 2, "two draws (front, back)");
    for (const auto& draw : m.draws) check(draw.level == 0 && draw.node == 1 && draw.material == 0, "a draw on Part_LOD1, the nearest there is");
    check(m.level_distances.empty(), "one level, no distances");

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
        // Several together (a prefab's): one alone at the origin is the same
        // picture; two stand apart, a lamp glows where it is.
        const assets::ThumbnailModel one{.model = &m, .images = images};
        check(assets::models_thumbnail(std::span(&one, 1), {}, 64) == picture, "one model of several is drawn as alone");
        const std::vector<std::uint8_t> blue{30, 40, 200, 255, 30, 40, 200, 255, 30, 40, 200, 255, 30, 40, 200, 255};
        const std::vector<assets::ThumbnailTexture> other(m.images.size(), assets::ThumbnailTexture{.width = 2, .height = 2, .pixels = blue.data()});
        const std::vector<assets::ThumbnailModel> pair{one, {.model = &m, .images = other, .place = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 6, 0}}};
        const std::vector<assets::ThumbnailLamp> lamps{{.position = {0, 12, 0}, .colour = {1.0f, 0.8f, 0.2f}}};
        const auto both = assets::models_thumbnail(pair, lamps, 64);
        std::size_t reds = 0, blues = 0, glow = 0;
        int lowest_blue = 0, highest_red = 64, lowest_glow = 0;
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x) {
                const auto* p = both.data() + (static_cast<std::size_t>(y) * 64 + static_cast<std::size_t>(x)) * 4;
                if (p[3] < 40) continue;
                if (p[0] > 2 * p[2] && p[0] > 2 * p[1]) {
                    ++reds;
                    highest_red = (std::min)(highest_red, y);
                } else if (p[2] > 2 * p[0] && p[2] > 2 * p[1]) {
                    ++blues;
                    lowest_blue = (std::max)(lowest_blue, y);
                } else if (p[0] > 150 && p[1] > 120) {
                    ++glow;
                    lowest_glow = (std::max)(lowest_glow, y);
                }
            }
        check(reds > 4 && blues > 4 && glow > 4, "both models and the lamp are in the picture");
        check(lowest_blue < highest_red && lowest_glow < lowest_blue, "the upper model over the lower, the lamp over both");
        check(assets::models_thumbnail({}, lamps, 32)[(16u * 32u + 16u) * 4u + 3u] > 200, "a lamp alone glows in the middle");
        const auto nothing = assets::models_thumbnail({}, {}, 16);
        check(std::all_of(nothing.begin(), nothing.end(), [](const std::uint8_t v) { return v == 0; }), "nothing in it: a clear picture");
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

    nodes_checks();
    surface_checks();
    animation_checks();
    broken_checks();
    files_checks();
    vfs_checks();

    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "gltf import: ok\n";
    return 0;
}
