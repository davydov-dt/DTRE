#include <openrts/trainz/gltf.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>

namespace openrts::trainz {

namespace {

struct BufferView {
    std::size_t offset = 0;
    std::size_t length = 0;
    int target = 0;
};

struct Accessor {
    int view = 0;
    int component_type = 5126;
    std::size_t count = 0;
    std::string type;
    std::array<float, 3> low{};
    std::array<float, 3> high{};
    bool has_bounds = false;
};

std::string json_string(const std::string_view text) {
    std::string out = "\"";
    for (const unsigned char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof buffer, "\\u%04x", c);
                out += buffer;
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
    }
    out.push_back('"');
    return out;
}

std::string number_text(const float value) {
    if (!std::isfinite(value)) return "0";
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.9g", static_cast<double>(value));
    return buffer;
}

std::string base64(const std::string& bytes) {
    static constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    std::size_t i = 0;
    while (i + 3 <= bytes.size()) {
        const std::uint32_t v = static_cast<unsigned char>(bytes[i]) << 16 | static_cast<unsigned char>(bytes[i + 1]) << 8 |
                                static_cast<unsigned char>(bytes[i + 2]);
        out.push_back(table[(v >> 18) & 63]);
        out.push_back(table[(v >> 12) & 63]);
        out.push_back(table[(v >> 6) & 63]);
        out.push_back(table[v & 63]);
        i += 3;
    }
    if (i < bytes.size()) {
        std::uint32_t v = static_cast<unsigned char>(bytes[i]) << 16;
        if (i + 1 < bytes.size()) v |= static_cast<unsigned char>(bytes[i + 1]) << 8;
        out.push_back(table[(v >> 18) & 63]);
        out.push_back(table[(v >> 12) & 63]);
        out.push_back(i + 1 < bytes.size() ? table[(v >> 6) & 63] : '=');
        out.push_back('=');
    }
    return out;
}

float normalized_component(const float a, const float b, const float c, const int axis) {
    const float length = std::sqrt(a * a + b * b + c * c);
    if (!(length > 1e-20f) || !std::isfinite(length)) return axis == 1 ? 1.0f : 0.0f;
    const float value = axis == 0 ? a : (axis == 1 ? b : c);
    return std::isfinite(value) ? value / length : 0.0f;
}

} // namespace

GltfWriteResult write_im_gltf(const std::vector<GltfImPart>& parts, const GltfTextureResolver& resolver) {
    GltfWriteResult result;
    std::string buffer;
    std::vector<BufferView> views;
    std::vector<Accessor> accessors;
    struct MaterialOut {
        std::string name;
        float base_color[4]{1, 1, 1, 1};
        float emissive[3]{0, 0, 0};
        bool double_sided = false;
        bool blend = false;
        bool alpha_mask = false;
        int texture = -1;
    };
    struct ImageOut {
        std::string uri;
    };
    std::vector<MaterialOut> materials;
    std::vector<ImageOut> images;
    std::vector<std::string> texture_uris;
    std::unordered_map<std::string, int> image_index;
    std::unordered_map<std::string, int> texture_index;

    struct PrimitiveOut {
        int positions = 0, normals = 0, uvs = 0, indices = 0, material = 0;
    };
    struct MeshOut {
        std::string name;
        std::vector<PrimitiveOut> primitives;
    };
    struct NodeOut {
        std::string name;
        int mesh = 0;
    };
    std::vector<MeshOut> meshes;
    std::vector<NodeOut> nodes;

    const auto add_view = [&](const std::string& bytes, const int target) {
        while (buffer.size() % 4 != 0) buffer.push_back('\0');
        BufferView view;
        view.offset = buffer.size();
        view.length = bytes.size();
        view.target = target;
        buffer += bytes;
        views.push_back(view);
        return static_cast<int>(views.size() - 1);
    };

    for (std::size_t part_index = 0; part_index < parts.size(); ++part_index) {
        const auto& part = parts[part_index];
        if (!part.model || !part.model->ok()) continue;
        std::map<int, std::vector<const ImChunk*>> by_lod;
        for (const auto& chunk : part.model->chunks) {
            if (!chunk.triangles() || chunk.vertex_count() == 0 || chunk.indices.size() < 3) continue;
            by_lod[std::clamp(part.lod + chunk.lod, 0, 15)].push_back(&chunk);
        }
        for (const auto& [lod, chunks] : by_lod) {
            MeshOut mesh;
            mesh.name = (part.name.empty() ? "mesh_" + std::to_string(part_index) : part.name) + "_lod" + std::to_string(lod);
            const std::string node_name = mesh.name + "_LOD" + std::to_string(lod);
            for (const auto* chunk_ptr : chunks) {
                const auto& chunk = *chunk_ptr;
                const std::size_t vertex_count = chunk.vertex_count();
                const std::size_t index_count = chunk.indices.size() / 3 * 3;
                std::vector<float> positions(vertex_count * 3);
                std::vector<float> normals(vertex_count * 3);
                std::vector<float> uvs(vertex_count * 2, 0.0f);
                std::array<float, 3> low{1e30f, 1e30f, 1e30f};
                std::array<float, 3> high{-1e30f, -1e30f, -1e30f};
                for (std::size_t v = 0; v < vertex_count; ++v) {
                    const float mx = chunk.positions[v * 3];
                    const float my = chunk.positions[v * 3 + 1];
                    const float mz = chunk.positions[v * 3 + 2];
                    const auto& m = part.transform;
                    const float tx = m[0] * mx + m[1] * my + m[2] * mz + m[3];
                    const float ty = m[4] * mx + m[5] * my + m[6] * mz + m[7];
                    const float tz = m[8] * mx + m[9] * my + m[10] * mz + m[11];
                    const float gx = ty, gy = tz, gz = tx;
                    positions[v * 3] = gx;
                    positions[v * 3 + 1] = gy;
                    positions[v * 3 + 2] = gz;
                    low[0] = (std::min)(low[0], gx);
                    low[1] = (std::min)(low[1], gy);
                    low[2] = (std::min)(low[2], gz);
                    high[0] = (std::max)(high[0], gx);
                    high[1] = (std::max)(high[1], gy);
                    high[2] = (std::max)(high[2], gz);
                    if (chunk.normals.size() >= vertex_count * 3) {
                        const float nx = chunk.normals[v * 3];
                        const float ny = chunk.normals[v * 3 + 1];
                        const float nz = chunk.normals[v * 3 + 2];
                        const float tnx = normalized_component(m[0] * nx + m[1] * ny + m[2] * nz,
                                                               m[4] * nx + m[5] * ny + m[6] * nz,
                                                               m[8] * nx + m[9] * ny + m[10] * nz, 0);
                        const float tny = normalized_component(m[0] * nx + m[1] * ny + m[2] * nz,
                                                               m[4] * nx + m[5] * ny + m[6] * nz,
                                                               m[8] * nx + m[9] * ny + m[10] * nz, 1);
                        const float tnz = normalized_component(m[0] * nx + m[1] * ny + m[2] * nz,
                                                               m[4] * nx + m[5] * ny + m[6] * nz,
                                                               m[8] * nx + m[9] * ny + m[10] * nz, 2);
                        normals[v * 3] = tny;
                        normals[v * 3 + 1] = tnz;
                        normals[v * 3 + 2] = tnx;
                    } else {
                        normals[v * 3 + 1] = 1.0f;
                    }
                    if (chunk.uvs.size() >= vertex_count * 2) {
                        uvs[v * 2] = chunk.uvs[v * 2];
                        uvs[v * 2 + 1] = chunk.uvs[v * 2 + 1];
                    }
                }
                std::string position_bytes, normal_bytes, uv_bytes, index_bytes;
                position_bytes.resize(positions.size() * 4);
                std::memcpy(position_bytes.data(), positions.data(), position_bytes.size());
                normal_bytes.resize(normals.size() * 4);
                std::memcpy(normal_bytes.data(), normals.data(), normal_bytes.size());
                uv_bytes.resize(uvs.size() * 4);
                std::memcpy(uv_bytes.data(), uvs.data(), uv_bytes.size());
                std::vector<std::uint32_t> indices(chunk.indices.begin(), chunk.indices.begin() + static_cast<std::ptrdiff_t>(index_count));
                for (auto& index : indices)
                    if (index >= vertex_count) index = 0;
                index_bytes.resize(indices.size() * 4);
                std::memcpy(index_bytes.data(), indices.data(), index_bytes.size());

                PrimitiveOut primitive;
                primitive.positions = static_cast<int>(accessors.size());
                accessors.push_back({add_view(position_bytes, 34962), 5126, vertex_count, "VEC3", low, high, true});
                primitive.normals = static_cast<int>(accessors.size());
                accessors.push_back({add_view(normal_bytes, 34962), 5126, vertex_count, "VEC3", {}, {}, false});
                primitive.uvs = static_cast<int>(accessors.size());
                accessors.push_back({add_view(uv_bytes, 34962), 5126, vertex_count, "VEC2", {}, {}, false});
                primitive.indices = static_cast<int>(accessors.size());
                accessors.push_back({add_view(index_bytes, 34963), 5125, index_count, "SCALAR", {}, {}, false});

                MaterialOut material;
                material.name = chunk.material.name.empty() ? "material_" + std::to_string(chunk.index) : chunk.material.name;
                for (int k = 0; k < 3; ++k) {
                    material.base_color[k] = std::clamp(chunk.material.diffuse[k], 0.0f, 1.0f);
                    material.emissive[k] = std::clamp(chunk.material.emissive[k], 0.0f, 1.0f);
                }
                material.base_color[3] = std::clamp(chunk.material.opacity, 0.0f, 1.0f);
                material.double_sided = chunk.material.two_sided;
                material.blend = material.base_color[3] < 0.999f;
                material.alpha_mask = chunk.material.alpha_mask;
                bool has_opacity_texture = false;
                std::string diffuse_source;
                for (const auto& slot : chunk.material.textures) {
                    if (slot.slot_type == 6) has_opacity_texture = true;
                    if (slot.slot_type == 1 && diffuse_source.empty()) diffuse_source = slot.source;
                }
                if (diffuse_source.empty()) {
                    for (const auto& slot : chunk.material.textures) {
                        if (slot.slot_type == 6 || slot.slot_type == 2 || slot.slot_type == 3) {
                            diffuse_source = slot.source;
                            break;
                        }
                    }
                }
                if (has_opacity_texture) material.blend = true;
                if (!diffuse_source.empty() && resolver) {
                    const auto uri = resolver(diffuse_source, 1);
                    if (!uri.empty()) {
                        auto image_it = image_index.find(uri);
                        if (image_it == image_index.end()) {
                            image_index.emplace(uri, static_cast<int>(images.size()));
                            images.push_back({uri});
                        }
                        auto texture_it = texture_index.find(uri);
                        if (texture_it == texture_index.end()) {
                            texture_it = texture_index.emplace(uri, static_cast<int>(texture_uris.size())).first;
                            texture_uris.push_back(uri);
                            result.used_textures.push_back(uri);
                        }
                        material.texture = texture_it->second;
                    }
                }
                primitive.material = static_cast<int>(materials.size());
                materials.push_back(std::move(material));
                mesh.primitives.push_back(primitive);
            }
            if (mesh.primitives.empty()) continue;
            meshes.push_back(std::move(mesh));
            nodes.push_back({node_name, static_cast<int>(meshes.size() - 1)});
        }
    }
    if (meshes.empty()) {
        result.error = "no triangles to write";
        return result;
    }

    std::ostringstream out;
    out << "{\"asset\":{\"version\":\"2.0\",\"generator\":\"openrts-trainz-convert\"},";
    out << "\"scene\":0,\"scenes\":[{\"nodes\":[";
    for (std::size_t i = 0; i < nodes.size(); ++i) out << (i ? "," : "") << i;
    out << "]}],\"nodes\":[";
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        out << (i ? "," : "") << "{\"name\":" << json_string(nodes[i].name) << ",\"mesh\":" << nodes[i].mesh << "}";
    }
    out << "],\"meshes\":[";
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        out << (i ? "," : "") << "{\"name\":" << json_string(meshes[i].name) << ",\"primitives\":[";
        for (std::size_t p = 0; p < meshes[i].primitives.size(); ++p) {
            const auto& primitive = meshes[i].primitives[p];
            out << (p ? "," : "") << "{\"attributes\":{\"POSITION\":" << primitive.positions << ",\"NORMAL\":" << primitive.normals
                << ",\"TEXCOORD_0\":" << primitive.uvs << "},\"indices\":" << primitive.indices << ",\"material\":" << primitive.material
                << ",\"mode\":4}";
        }
        out << "]}";
    }
    out << "],\"materials\":[";
    for (std::size_t i = 0; i < materials.size(); ++i) {
        const auto& m = materials[i];
        out << (i ? "," : "") << "{\"name\":" << json_string(m.name) << ",\"pbrMetallicRoughness\":{\"baseColorFactor\":["
            << number_text(m.base_color[0]) << "," << number_text(m.base_color[1]) << "," << number_text(m.base_color[2]) << ","
            << number_text(m.base_color[3]) << "],\"metallicFactor\":0,\"roughnessFactor\":0.8";
        if (m.texture >= 0) out << ",\"baseColorTexture\":{\"index\":" << m.texture << "}";
        out << "}";
        if (m.double_sided) out << ",\"doubleSided\":true";
        if (m.alpha_mask) out << ",\"alphaMode\":\"MASK\",\"alphaCutoff\":0.5";
        else if (m.blend) out << ",\"alphaMode\":\"BLEND\"";
        if (m.emissive[0] > 0.001f || m.emissive[1] > 0.001f || m.emissive[2] > 0.001f)
            out << ",\"emissiveFactor\":[" << number_text(m.emissive[0]) << "," << number_text(m.emissive[1]) << ","
                << number_text(m.emissive[2]) << "]";
        out << "}";
    }
    out << "]";
    if (!images.empty()) {
        out << ",\"images\":[";
        for (std::size_t i = 0; i < images.size(); ++i) out << (i ? "," : "") << "{\"uri\":" << json_string(images[i].uri) << "}";
        out << "],\"textures\":[";
        for (std::size_t i = 0; i < texture_uris.size(); ++i) {
            const int image = image_index.at(texture_uris[i]);
            out << (i ? "," : "") << "{\"source\":" << image << "}";
        }
        out << "]";
    }
    out << ",\"bufferViews\":[";
    for (std::size_t i = 0; i < views.size(); ++i) {
        out << (i ? "," : "") << "{\"buffer\":0,\"byteOffset\":" << views[i].offset << ",\"byteLength\":" << views[i].length;
        if (views[i].target != 0) out << ",\"target\":" << views[i].target;
        out << "}";
    }
    out << "],\"accessors\":[";
    for (std::size_t i = 0; i < accessors.size(); ++i) {
        const auto& a = accessors[i];
        out << (i ? "," : "") << "{\"bufferView\":" << a.view << ",\"componentType\":" << a.component_type << ",\"count\":" << a.count
            << ",\"type\":" << json_string(a.type);
        if (a.has_bounds) {
            out << ",\"min\":[" << number_text(a.low[0]) << "," << number_text(a.low[1]) << "," << number_text(a.low[2]) << "],\"max\":["
                << number_text(a.high[0]) << "," << number_text(a.high[1]) << "," << number_text(a.high[2]) << "]";
        }
        out << "}";
    }
    out << "],\"buffers\":[{\"byteLength\":" << buffer.size() << ",\"uri\":\"data:application/octet-stream;base64," << base64(buffer)
        << "\"}]}";
    result.json = out.str();
    return result;
}

} // namespace openrts::trainz
