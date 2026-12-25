#include <openrts/assets/gltf_import.hpp>
#include <openrts/formats/png_file.hpp>

#define CGLTF_IMPLEMENTATION
#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <cgltf.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>

namespace openrts::assets {

namespace {

constexpr float frames_per_second = 30.0f;

std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// cgltf's files through the caller's reader (the VFS, the project's folder).
cgltf_result read_file(const cgltf_memory_options*, const cgltf_file_options* file, const char* path, cgltf_size* size, void** data) {
    const auto* reader = static_cast<const GltfFileReader*>(file->user_data);
    if (!reader || !*reader) return cgltf_result_file_not_found;
    const auto bytes = (*reader)(path);
    if (!bytes) return cgltf_result_file_not_found;
    void* copy = std::malloc(bytes->empty() ? 1 : bytes->size());
    if (!copy) return cgltf_result_out_of_memory;
    if (!bytes->empty()) std::memcpy(copy, bytes->data(), bytes->size());
    *size = bytes->size();
    *data = copy;
    return cgltf_result_success;
}

void release_file(const cgltf_memory_options*, const cgltf_file_options*, void* data) {
    std::free(data);
}

std::optional<std::string> base64(std::string_view text) {
    static constexpr auto value = [](const char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    std::string out;
    out.reserve(text.size() / 4 * 3);
    std::uint32_t bits = 0;
    int count = 0;
    for (const char c : text) {
        if (c == '=' || c == '\r' || c == '\n' || c == ' ') continue;
        const int v = value(c);
        if (v < 0) return std::nullopt;
        bits = bits << 6 | static_cast<std::uint32_t>(v);
        count += 6;
        if (count >= 8) {
            count -= 8;
            out.push_back(static_cast<char>((bits >> count) & 0xFFu));
        }
    }
    return out;
}

std::string extension_of_mime(std::string_view mime) {
    if (mime.find("jpeg") != std::string_view::npos || mime.find("jpg") != std::string_view::npos) return ".jpg";
    return ".png";
}

// A node's name ending in `_LOD<n>` (any case): n.
std::optional<int> lod_of(std::string_view name) {
    const auto low = lower(name);
    const auto at = low.rfind("_lod");
    if (at == std::string::npos || at + 4 >= low.size()) return std::nullopt;
    int n = 0;
    for (std::size_t i = at + 4; i < low.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(low[i]))) return std::nullopt;
        n = n * 10 + (low[i] - '0');
        if (n > 15) return std::nullopt;
    }
    return n;
}

using Matrix = std::array<float, 16>; // column-major, as glTF's

Matrix multiply(const Matrix& a, const Matrix& b) {
    Matrix out{};
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) sum += a[k * 4 + r] * b[c * 4 + k];
            out[c * 4 + r] = sum;
        }
    return out;
}

std::array<float, 3> transform_point(const Matrix& m, const float (&p)[3]) {
    return {m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12], m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13],
            m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14]};
}

// Linear to sRGB, a byte.
std::uint8_t srgb_byte(const float linear) {
    const float v = std::clamp(linear, 0.0f, 1.0f);
    const float s = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    return static_cast<std::uint8_t>(std::lround(s * 255.0f));
}

std::uint32_t pack_colour(const float (&c)[4]) {
    const auto byte = [](const float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return byte(c[3]) << 24 | byte(c[0]) << 16 | byte(c[1]) << 8 | byte(c[2]);
}

} // namespace

GltfImport import_gltf(const std::string_view bytes, const std::string_view name, const GltfFileReader& read, const GltfImportOptions& options) {
    GltfImport out;
    Model& m = out.model;
    m.origin.importer = "gltf";
    m.origin.importer_version = gltf_importer_version;

    cgltf_options parse_options{};
    parse_options.file.read = &read_file;
    parse_options.file.release = &release_file;
    parse_options.file.user_data = const_cast<GltfFileReader*>(&read);
    cgltf_data* parsed = nullptr;
    if (const auto result = cgltf_parse(&parse_options, bytes.data(), bytes.size(), &parsed); result != cgltf_result_success) {
        m.error = "not a glTF file openRTS reads (cgltf: " + std::to_string(static_cast<int>(result)) + ")";
        return out;
    }
    const std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(parsed, &cgltf_free);
    // Extensions it cannot draw without: the file is not taken.
    for (cgltf_size i = 0; i < data->extensions_required_count; ++i) {
        const std::string extension = data->extensions_required[i];
        if (extension != "KHR_materials_emissive_strength" && extension != "KHR_texture_transform" && extension != "KHR_materials_unlit") {
            m.error = "it needs the glTF extension " + extension + ", which openRTS does not read";
            return out;
        }
    }
    const std::string file_name(name);
    if (const auto result = cgltf_load_buffers(&parse_options, data.get(), file_name.c_str()); result != cgltf_result_success) {
        m.error = "its buffers cannot be read (a .bin missing?)";
        return out;
    }
    if (cgltf_validate(data.get()) != cgltf_result_success) out.warnings.push_back("the file does not validate; read as far as it goes");

    const float scale = options.scale;
    const bool mirror = options.mirror_z;
    // glTF's right-handed axes to MSTS's: S·M·S with S = diag(1, 1, -1).
    const auto convert = [&](Matrix l) {
        if (mirror)
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r)
                    if ((c == 2) != (r == 2)) l[c * 4 + r] = -l[c * 4 + r];
        l[12] *= scale;
        l[13] *= scale;
        l[14] *= scale;
        return l;
    };

    // The default scene's nodes, parents before children.
    const cgltf_scene* scene = data->scene ? data->scene : (data->scenes_count ? &data->scenes[0] : nullptr);
    std::vector<const cgltf_node*> order;
    std::map<const cgltf_node*, std::int32_t> index_of;
    const auto visit = [&](const auto& self, const cgltf_node* node, const std::int32_t parent) -> void {
        if (index_of.contains(node) || order.size() > 65535) return;
        const auto index = static_cast<std::int32_t>(order.size());
        index_of[node] = index;
        order.push_back(node);
        m.parents.push_back(parent);
        for (cgltf_size c = 0; c < node->children_count; ++c) self(self, node->children[c], index);
    };
    if (scene) {
        for (cgltf_size i = 0; i < scene->nodes_count; ++i) visit(visit, scene->nodes[i], -1);
    } else {
        for (cgltf_size i = 0; i < data->nodes_count; ++i)
            if (!data->nodes[i].parent) visit(visit, &data->nodes[i], -1);
    }
    std::vector<Matrix> world(order.size());
    std::vector<int> level(order.size(), 0);
    m.nodes.resize(order.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        const auto* node = order[i];
        Matrix local{};
        cgltf_node_transform_local(node, local.data());
        local = convert(local);
        auto& stored = m.nodes[i];
        // MSTS's rows (row vectors) are the columns.
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 3; ++r) stored.values[c * 3 + r] = local[c * 4 + r];
        stored.name = node->name ? node->name : "node" + std::to_string(i);
        const auto parent = m.parents[i];
        world[i] = parent >= 0 ? multiply(world[static_cast<std::size_t>(parent)], local) : local;
        if (const auto lod = lod_of(stored.name)) level[i] = *lod;
        else if (parent >= 0) level[i] = level[static_cast<std::size_t>(parent)];
        if (node->skin) out.warnings.push_back(stored.name + ": skinning is left out (drawn as bound)");
    }
    if (m.nodes.empty()) {
        m.nodes.push_back({.values = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, .name = "MAIN"});
        m.parents.push_back(-1);
        world.push_back({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
        level.push_back(0);
    }

    // The images: a file beside the model by its URI, or one it carries.
    std::map<const cgltf_image*, std::string> image_names;
    const auto image_name = [&](const cgltf_texture_view& view) -> std::optional<std::string> {
        if (!view.texture) return std::nullopt;
        const cgltf_image* image = view.texture->image;
        if (!image) {
            out.warnings.push_back("a texture without a PNG or JPEG image (KHR_texture_basisu?) is left out");
            return std::nullopt;
        }
        if (view.texcoord > 1) out.warnings.push_back("a texture on uv set " + std::to_string(view.texcoord) + " is drawn on the first");
        if (view.has_transform) out.warnings.push_back("a texture transform (KHR_texture_transform) is left out");
        if (const auto it = image_names.find(image); it != image_names.end()) return it->second;
        std::string result;
        const std::string uri = image->uri ? image->uri : "";
        if (!uri.empty() && uri.rfind("data:", 0) != 0) {
            std::string decoded = uri;
            decoded.resize(cgltf_decode_uri(decoded.data()));
            result = decoded;
        } else {
            std::string bytes_of;
            std::string mime = image->mime_type ? image->mime_type : "";
            if (!uri.empty()) {
                const auto comma = uri.find(',');
                if (comma != std::string::npos && uri.substr(0, comma).find(";base64") != std::string::npos) {
                    if (mime.empty()) mime = uri.substr(5, uri.find(';') - 5);
                    if (auto decoded = base64(std::string_view(uri).substr(comma + 1))) bytes_of = std::move(*decoded);
                }
            } else if (image->buffer_view) {
                if (const auto* start = cgltf_buffer_view_data(image->buffer_view))
                    bytes_of.assign(reinterpret_cast<const char*>(start), image->buffer_view->size);
            }
            if (bytes_of.empty()) {
                out.warnings.push_back("an image could not be read");
                return std::nullopt;
            }
            const auto slash = file_name.find_last_of("/\\");
            const std::string base = slash == std::string::npos ? file_name : file_name.substr(slash + 1);
            const auto ext = extension_of_mime(mime);
            result = base + ".image" + std::to_string(out.embedded.size()) + ext;
            out.embedded.push_back({.name = result, .bytes = std::move(bytes_of), .extension = ext});
        }
        image_names.emplace(image, result);
        return result;
    };
    std::map<std::string, std::uint32_t> drawn_images;
    const auto drawn_image = [&](const std::string& image) {
        if (const auto it = drawn_images.find(image); it != drawn_images.end()) return it->second;
        const auto index = static_cast<std::uint32_t>(m.images.size());
        m.images.push_back(image);
        drawn_images.emplace(image, index);
        return index;
    };
    // A material without a base colour texture: a small image of its colour
    // (openRTS's RTS path draws a primitive without a texture black, as RTS).
    std::map<std::uint32_t, std::string> colour_images;
    const auto colour_image = [&](const float (&factor)[4]) {
        const std::array<std::uint8_t, 4> rgba{srgb_byte(factor[0]), srgb_byte(factor[1]), srgb_byte(factor[2]),
                                               static_cast<std::uint8_t>(std::lround(std::clamp(factor[3], 0.0f, 1.0f) * 255.0f))};
        const auto packed = static_cast<std::uint32_t>(rgba[0]) << 24 | static_cast<std::uint32_t>(rgba[1]) << 16 | static_cast<std::uint32_t>(rgba[2]) << 8 | rgba[3];
        if (const auto it = colour_images.find(packed); it != colour_images.end()) return it->second;
        std::vector<std::uint8_t> pixels;
        for (int i = 0; i < 16; ++i) pixels.insert(pixels.end(), rgba.begin(), rgba.end());
        const auto slash = file_name.find_last_of("/\\");
        const std::string base = slash == std::string::npos ? file_name : file_name.substr(slash + 1);
        auto result = base + ".colour" + std::to_string(colour_images.size()) + ".png";
        out.embedded.push_back({.name = result, .bytes = formats::encode_png(4, 4, pixels), .extension = ".png"});
        colour_images.emplace(packed, result);
        return result;
    };
    const auto map_of = [&](const cgltf_texture_view& view) -> std::optional<formats::MaterialMap> {
        // Its UV set: TEXCOORD_1 the second (MaterialMap::uv).
        if (const auto image = image_name(view))
            return formats::MaterialMap{.path = *image, .from = {}, .uv = static_cast<std::uint8_t>(view.texcoord == 1 ? 1 : 0)};
        return std::nullopt;
    };

    // The materials: one per glTF material and node (MSTS's primitive
    // states hang on a matrix; the material files select by it).
    std::map<std::pair<const cgltf_material*, std::int32_t>, std::uint32_t> material_of;
    const auto material = [&](const cgltf_material* source, const std::int32_t node) -> std::uint32_t {
        const auto key = std::pair{source, node};
        if (const auto it = material_of.find(key); it != material_of.end()) return it->second;
        Material made;
        made.name = source && source->name ? source->name : (source ? "material" : "default");
        made.vertex_state = true;
        made.node = node;
        made.light_material = -5;
        formats::MaterialPatch patch;
        if (source) {
            const bool blend = source->alpha_mode == cgltf_alpha_mode_blend;
            made.shader = blend ? "BlendATexDiff" : "TexDiff";
            if (source->alpha_mode == cgltf_alpha_mode_mask) made.alpha_test = 1;
            if (source->unlit) made.light_material = -8; // full bright
            if (source->has_pbr_metallic_roughness) {
                const auto& pbr = source->pbr_metallic_roughness;
                if (const auto image = image_name(pbr.base_color_texture)) {
                    if (pbr.base_color_texture.texcoord == 1) out.warnings.push_back(made.name + ": its base colour on uv set 1 is drawn on the first");
                    made.textures.push_back({.image = drawn_image(*image), .filter = "MipLinear", .mip_bias = 0.0f});
                    made.texture_count = 1;
                    patch.base_color_factor = std::array{pbr.base_color_factor[0], pbr.base_color_factor[1], pbr.base_color_factor[2], pbr.base_color_factor[3]};
                } else {
                    // Its colour in the image, the factor not again.
                    made.textures.push_back({.image = drawn_image(colour_image(pbr.base_color_factor)), .filter = "MipLinear", .mip_bias = 0.0f});
                    made.texture_count = 1;
                }
                patch.roughness = pbr.roughness_factor;
                patch.metallic = pbr.metallic_factor;
                if (auto orm = map_of(pbr.metallic_roughness_texture)) {
                    patch.orm = std::move(orm);
                    patch.layout = formats::OrmLayout::orm;
                    // Its red is glTF's occlusion only when the occlusion
                    // texture is the same image; else none from it.
                    const bool same = source->occlusion_texture.texture && pbr.metallic_roughness_texture.texture
                        && source->occlusion_texture.texture->image == pbr.metallic_roughness_texture.texture->image;
                    if (same) patch.ao_strength = source->occlusion_texture.scale;
                    else if (auto ao = map_of(source->occlusion_texture)) {
                        patch.ao_map = std::move(ao);
                        patch.ao_strength = source->occlusion_texture.scale;
                    } else {
                        patch.ao_strength = 0.0f;
                    }
                } else if (auto ao = map_of(source->occlusion_texture)) {
                    patch.ao_map = std::move(ao);
                    patch.ao_strength = source->occlusion_texture.scale;
                }
            } else {
                out.warnings.push_back(made.name + ": not a metallic-roughness material; drawn plain");
                static constexpr float white[4]{1.0f, 1.0f, 1.0f, 1.0f};
                made.textures.push_back({.image = drawn_image(colour_image(white)), .filter = "MipLinear", .mip_bias = 0.0f});
                made.texture_count = 1;
            }
            if (auto normal = map_of(source->normal_texture)) {
                patch.normal = std::move(normal);
                patch.normal_y = formats::NormalY::up;
                patch.normal_strength = std::clamp(source->normal_texture.scale, 0.0f, 2.0f);
            }
            if (auto emissive = map_of(source->emissive_texture)) patch.emissive = std::move(emissive);
            if (source->emissive_factor[0] > 0.0f || source->emissive_factor[1] > 0.0f || source->emissive_factor[2] > 0.0f || patch.emissive)
                patch.emissive_factor = std::array{source->emissive_factor[0], source->emissive_factor[1], source->emissive_factor[2]};
            if (source->has_emissive_strength) patch.emissive_strength = std::clamp(source->emissive_strength.emissive_strength, 0.0f, 100.0f);
            patch.alpha_mode = source->alpha_mode == cgltf_alpha_mode_blend   ? formats::AlphaMode::blend
                               : source->alpha_mode == cgltf_alpha_mode_mask ? formats::AlphaMode::mask
                                                                              : formats::AlphaMode::opaque;
            if (source->alpha_mode == cgltf_alpha_mode_mask) patch.alpha_cutoff = source->alpha_cutoff;
            if (source->double_sided) patch.double_sided = true;
        } else {
            // glTF's default material: white.
            made.shader = "TexDiff";
            static constexpr float white[4]{1.0f, 1.0f, 1.0f, 1.0f};
            made.textures.push_back({.image = drawn_image(colour_image(white)), .filter = "MipLinear", .mip_bias = 0.0f});
            made.texture_count = 1;
        }
        const auto index = static_cast<std::uint32_t>(m.materials.size());
        m.materials.push_back(std::move(made));
        m.material_patches.push_back(std::move(patch));
        material_of.emplace(key, index);
        return index;
    };

    // The meshes, each primitive's triangles once (a mesh on several nodes
    // drawn from the same indices).
    struct Range {
        std::uint32_t first = 0, count = 0;      // its indices
        std::uint32_t back_first = 0, back_count = 0; // a double-sided one's back
    };
    std::map<const cgltf_primitive*, Range> ranges;
    bool warned_type = false, warned_targets = false, warned_uv1 = false;
    const auto primitive_range = [&](const cgltf_primitive& primitive) -> std::optional<Range> {
        if (const auto it = ranges.find(&primitive); it != ranges.end()) return it->second;
        if (primitive.type != cgltf_primitive_type_triangles) {
            if (!warned_type) out.warnings.push_back("points, lines and strips are left out (triangles only)");
            warned_type = true;
            return std::nullopt;
        }
        if (primitive.targets_count && !warned_targets) {
            out.warnings.push_back("morph targets are left out");
            warned_targets = true;
        }
        const cgltf_accessor *position = nullptr, *normal = nullptr, *uv = nullptr, *uv2 = nullptr, *colour = nullptr;
        for (cgltf_size a = 0; a < primitive.attributes_count; ++a) {
            const auto& attribute = primitive.attributes[a];
            if (attribute.type == cgltf_attribute_type_position) position = attribute.data;
            else if (attribute.type == cgltf_attribute_type_normal) normal = attribute.data;
            else if (attribute.type == cgltf_attribute_type_texcoord && attribute.index == 0) uv = attribute.data;
            else if (attribute.type == cgltf_attribute_type_texcoord && attribute.index == 1) uv2 = attribute.data;
            else if (attribute.type == cgltf_attribute_type_texcoord && !warned_uv1) {
                out.warnings.push_back("uv sets past the second are left out");
                warned_uv1 = true;
            } else if (attribute.type == cgltf_attribute_type_color && attribute.index == 0) colour = attribute.data;
        }
        if (!position || position->count == 0) return std::nullopt;
        if (uv2) m.second_uv = true;
        const auto base = static_cast<std::uint32_t>(m.vertices.size());
        const auto count = position->count;
        if (count > (1u << 24)) return std::nullopt;
        m.vertices.resize(base + count);
        for (cgltf_size v = 0; v < count; ++v) {
            auto& vertex = m.vertices[base + v];
            float p[3]{};
            cgltf_accessor_read_float(position, v, p, 3);
            vertex.position[0] = p[0] * scale;
            vertex.position[1] = p[1] * scale;
            vertex.position[2] = (mirror ? -p[2] : p[2]) * scale;
            if (normal) {
                float n[3]{};
                cgltf_accessor_read_float(normal, v, n, 3);
                vertex.normal[0] = n[0];
                vertex.normal[1] = n[1];
                vertex.normal[2] = mirror ? -n[2] : n[2];
            }
            if (uv) {
                float t[2]{};
                cgltf_accessor_read_float(uv, v, t, 2);
                vertex.uv[0] = t[0];
                vertex.uv[1] = t[1];
            }
            // The second set (material maps with uv 1), else the first's.
            if (uv2) {
                float t[2]{};
                cgltf_accessor_read_float(uv2, v, t, 2);
                vertex.uv2[0] = t[0];
                vertex.uv2[1] = t[1];
            } else {
                vertex.uv2[0] = vertex.uv[0];
                vertex.uv2[1] = vertex.uv[1];
            }
            float c[4]{1.0f, 1.0f, 1.0f, 1.0f};
            if (colour) cgltf_accessor_read_float(colour, v, c, cgltf_num_components(colour->type));
            vertex.colour1 = pack_colour(c);
            vertex.colour2 = 0;
        }
        std::vector<std::uint32_t> triangles;
        if (primitive.indices) {
            triangles.resize(primitive.indices->count);
            for (cgltf_size i = 0; i < primitive.indices->count; ++i) triangles[i] = static_cast<std::uint32_t>(cgltf_accessor_read_index(primitive.indices, i));
        } else {
            triangles.resize(count);
            for (cgltf_size i = 0; i < count; ++i) triangles[i] = static_cast<std::uint32_t>(i);
        }
        triangles.resize(triangles.size() / 3 * 3);
        for (auto& index : triangles)
            if (index >= count) index = 0;
        // No normals: each vertex the sum of its triangles' (area weighted).
        if (!normal) {
            for (std::size_t t = 0; t + 2 < triangles.size(); t += 3) {
                const auto& a = m.vertices[base + triangles[t]].position;
                const auto& b = m.vertices[base + triangles[t + 1]].position;
                const auto& c = m.vertices[base + triangles[t + 2]].position;
                const float u[3]{b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w[3]{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                // In glTF's winding; mirrored, the cross product turns over.
                float n[3]{u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
                if (mirror)
                    for (auto& x : n) x = -x;
                for (int k = 0; k < 3; ++k)
                    for (int j = 0; j < 3; ++j) m.vertices[base + triangles[t + k]].normal[j] += n[j];
            }
            for (std::uint32_t v = 0; v < count; ++v) {
                auto& n = m.vertices[base + v].normal;
                const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                if (length > 0.0f)
                    for (auto& x : n) x /= length;
                else
                    n[1] = 1.0f;
            }
        }
        Range range;
        range.first = static_cast<std::uint32_t>(m.indices.size());
        for (std::size_t t = 0; t + 2 < triangles.size(); t += 3) {
            // Mirrored: the winding reversed, so the front stays the front.
            m.indices.push_back(base + triangles[t]);
            m.indices.push_back(base + triangles[t + (mirror ? 2 : 1)]);
            m.indices.push_back(base + triangles[t + (mirror ? 1 : 2)]);
        }
        range.count = static_cast<std::uint32_t>(m.indices.size()) - range.first;
        // A double-sided material: its back, its own vertices facing it.
        if (primitive.material && primitive.material->double_sided) {
            const auto back = static_cast<std::uint32_t>(m.vertices.size());
            for (std::uint32_t v = 0; v < count; ++v) {
                auto vertex = m.vertices[base + v];
                for (auto& x : vertex.normal) x = -x;
                m.vertices.push_back(vertex);
            }
            range.back_first = static_cast<std::uint32_t>(m.indices.size());
            for (std::uint32_t i = range.first; i < range.first + range.count; i += 3) {
                m.indices.push_back(m.indices[i] - base + back);
                m.indices.push_back(m.indices[i + 2] - base + back);
                m.indices.push_back(m.indices[i + 1] - base + back);
            }
            range.back_count = static_cast<std::uint32_t>(m.indices.size()) - range.back_first;
        }
        ranges.emplace(&primitive, range);
        return range;
    };

    std::array<float, 3> low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    std::uint8_t top_level = 0;
    for (std::size_t i = 0; i < order.size(); ++i) {
        const auto* node = order[i];
        if (!node->mesh) continue;
        const auto node_index = static_cast<std::int32_t>(i);
        for (cgltf_size p = 0; p < node->mesh->primitives_count; ++p) {
            const auto& primitive = node->mesh->primitives[p];
            const auto range = primitive_range(primitive);
            if (!range || range->count == 0) continue;
            const auto material_index = material(primitive.material, node_index);
            const auto lod = static_cast<std::uint8_t>(level[i]);
            top_level = (std::max)(top_level, lod);
            m.draws.push_back({.first_index = range->first, .index_count = range->count, .material = material_index, .node = node_index, .level = lod});
            if (range->back_count)
                m.draws.push_back({.first_index = range->back_first, .index_count = range->back_count, .material = material_index, .node = node_index, .level = lod});
            // The bounds in the model's space (the node's place in it).
            for (std::uint32_t k = range->first; k < range->first + range->count; ++k) {
                const auto at = transform_point(world[i], m.vertices[m.indices[k]].position);
                for (int c = 0; c < 3; ++c) {
                    low[c] = (std::min)(low[c], at[c]);
                    high[c] = (std::max)(high[c], at[c]);
                }
            }
        }
    }
    if (m.draws.empty()) {
        low = {0.0f, 0.0f, 0.0f};
        high = {0.0f, 0.0f, 0.0f};
        out.warnings.push_back("no triangles to draw");
    }
    m.bounds_low = low;
    m.bounds_high = high;

    // The distance levels: the settings', else 100 m times 4 to the n, the
    // last never cut off.
    if (top_level > 0) {
        for (int l = 0; l <= top_level; ++l) {
            if (static_cast<std::size_t>(l) < options.lod_distances.size()) m.level_distances.push_back(options.lod_distances[static_cast<std::size_t>(l)]);
            else if (l == top_level) m.level_distances.push_back(100000.0f);
            else m.level_distances.push_back(100.0f * std::pow(4.0f, static_cast<float>(l)));
        }
    }

    // The animations: translation and rotation keys at 30 frames a second.
    bool warned_scale = false;
    for (cgltf_size a = 0; a < data->animations_count; ++a) {
        const auto& source = data->animations[a];
        Animation animation;
        animation.frame_rate = static_cast<std::uint32_t>(frames_per_second);
        std::map<std::int32_t, std::size_t> node_entry;
        std::uint32_t last_frame = 0;
        for (cgltf_size c = 0; c < source.channels_count; ++c) {
            const auto& channel = source.channels[c];
            if (!channel.target_node || !channel.sampler) continue;
            const auto found = index_of.find(channel.target_node);
            if (found == index_of.end()) continue;
            if (channel.target_path == cgltf_animation_path_type_scale || channel.target_path == cgltf_animation_path_type_weights) {
                if (!warned_scale) out.warnings.push_back("scale and morph weight animations are left out");
                warned_scale = true;
                continue;
            }
            if (channel.target_path != cgltf_animation_path_type_translation && channel.target_path != cgltf_animation_path_type_rotation) continue;
            const auto node = found->second;
            auto [entry, fresh] = node_entry.emplace(node, animation.nodes.size());
            if (fresh) {
                animation.nodes.push_back({.name = m.nodes[static_cast<std::size_t>(node)].name, .matrix_index = node});
            }
            auto& target = animation.nodes[entry->second];
            const auto* input = channel.sampler->input;
            const auto* output = channel.sampler->output;
            const bool cubic = channel.sampler->interpolation == cgltf_interpolation_type_cubic_spline;
            const cgltf_size per_key = cubic ? 3 : 1;
            for (cgltf_size k = 0; k < input->count; ++k) {
                float time = 0.0f;
                cgltf_accessor_read_float(input, k, &time, 1);
                const auto frame = static_cast<std::uint32_t>(std::lround((std::max)(time, 0.0f) * frames_per_second));
                last_frame = (std::max)(last_frame, frame);
                const cgltf_size value_index = k * per_key + (cubic ? 1 : 0);
                if (channel.target_path == cgltf_animation_path_type_translation) {
                    float t[3]{};
                    cgltf_accessor_read_float(output, value_index, t, 3);
                    formats::ShapePositionKey key{.frame = frame, .value = {t[0] * scale, t[1] * scale, (mirror ? -t[2] : t[2]) * scale}};
                    if (!target.positions.empty() && target.positions.back().frame == frame) target.positions.back() = key;
                    else target.positions.push_back(key);
                } else {
                    float q[4]{0.0f, 0.0f, 0.0f, 1.0f};
                    cgltf_accessor_read_float(output, value_index, q, 4);
                    // MSTS keeps the rotation's conjugate (formats::set_rotation
                    // writes its matrix as the rows); mirrored: (-x, -y, z, w)
                    // first, so (x, y, -z, w).
                    formats::ShapeRotationKey key{.frame = frame,
                                                  .value = {mirror ? q[0] : -q[0], mirror ? q[1] : -q[1], -q[2], q[3]}};
                    if (!target.rotations.empty() && target.rotations.back().frame == frame) target.rotations.back() = key;
                    else target.rotations.push_back(key);
                }
            }
        }
        if (animation.nodes.empty()) continue;
        animation.frame_count = last_frame + 1;
        m.animations.push_back(std::move(animation));
    }
    return out;
}

} // namespace openrts::assets
