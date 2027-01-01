// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-shape: MSTS / RTS shapes for artists (PBR stage 4, docs/pbr-materials.md).
//
//   openrts-shape export <file.s> [--out <folder>]
//   openrts-shape mirrors <file.s, or the installation's folder>
//
// mirrors: the side mirrors openRTS finds in the shape, or in every shape of
// the installation's trains (assets/mirror_faces.hpp), a line each.
//
// The shape's nearest distance level as glTF 2.0 (<name>.gltf, <name>.bin and
// its textures as PNG) to paint in Substance Painter or Blender: a node per
// matrix with its name and hierarchy, a mesh per node, a material per
// primitive state (named by its label in the shape) with the texture as its
// base colour, and in each material's extras.openrts what openRTS's material
// files select it by (the shape, the primitive state's index, label, image,
// node, shader and light material, and the steadiest `match`). The textures
// are found as the game finds them (beside the shape, its TEXTURES, the
// parent's TEXTURES) in the installation the shape is in.
//
// MSTS shapes are left-handed (x right, y up, z forward), glTF right-handed:
// z is negated and the triangles' order reversed. The texture coordinates
// are as they are: both put (0, 0) at the image's top left.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <openrts/assets/mirror_faces.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/ace_file.hpp>
#include <openrts/formats/ktx2_file.hpp>
#include <openrts/formats/material.hpp>
#include <openrts/formats/shape_animation.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/formats/shape_animation.hpp>
#include <openrts/formats/shape_binary.hpp>
#include <openrts/formats/shape_file.hpp>
#include <openrts/formats/shape_override.hpp>

namespace {

namespace fs = std::filesystem;
namespace json5 = openrts::core::json5;
using namespace openrts;
[[nodiscard]] std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

[[nodiscard]] fs::path from_utf8(const std::string_view text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

void usage() {
    std::cout << "openrts-shape export <file.s> [--out <folder>] [--ktx2]\n"
                 "  The shape's levels, animations, colours and materials as glTF 2.0 (.gltf, .bin, PNG or\n"
                 "  KTX2 with KHR_texture_basisu textures): a material per primitive state, what openRTS's\n"
                 "  material files select it by in its extras (docs/pbr-materials.md).\n"
                 "openrts-shape export-tree <folder> [--out-root <folder>] [--resume] [--list <file>] [--shard <i> <n>]\n"
                 "  Every .s under the folder as glTF (beside it, or mirrored under --out-root), referring to the\n"
                 "  .ktx2 beside its textures. --list names the shapes (relative to the root) instead.\n"
                 "openrts-shape mirrors <file.s or the installation's folder>\n"
                 "  The side mirrors openRTS finds in the shape, or in all the trains' shapes (docs/car-editor.md).\n";
}

// `mirrors`: what openRTS takes for mirrors, a line a face; its node, its
// middle and the way it looks (the car's space), its size.
[[nodiscard]] int list_mirrors(const fs::path& at) {
    std::error_code error;
    const auto absolute = fs::absolute(at, error);
    const bool one = fs::is_regular_file(absolute, error);
    const auto root = one ? core::find_installation_root(absolute.parent_path()) : std::optional(absolute);
    if (!root) {
        std::cerr << "openrts-shape: " << utf8(absolute) << " is not in an installation\n";
        return 1;
    }
    core::Vfs vfs;
    core::mount_installation(vfs, *root, core::load_installation_config(*root));
    std::vector<core::VirtualPath> shapes;
    if (one) {
        if (const auto path = core::VirtualPath::parse(utf8(fs::relative(absolute, *root, error)))) shapes.push_back(*path);
    } else {
        const auto trains = core::VirtualPath::parse("TRAINS/TRAINSET");
        for (const auto& folder : vfs.list(*trains)) {
            if (!folder.directory) continue;
            for (const auto& entry : vfs.list(folder.path))
                if (!entry.directory && core::fold_case(entry.path.extension()) == ".s") shapes.push_back(entry.path);
        }
    }
    std::set<std::string> folders;
    std::size_t with = 0, faces = 0;
    for (const auto& path : shapes) {
        auto loaded = assets::load_msts_shape(vfs, path);
        if (!loaded.model.ok()) {
            if (one) std::cerr << "openrts-shape: " << loaded.model.error << '\n';
            continue;
        }
        const auto found = assets::mirror_faces(loaded.model);
        if (found.empty()) continue;
        ++with;
        faces += found.size();
        folders.insert(path.parent().key());
        for (const auto& face : found) {
            char line[256];
            std::snprintf(line, sizeof line, "\t%.3f %.3f %.3f\t%.3f %.3f %.3f\t%.4f\t%zu\t%s", face.centre[0], face.centre[1], face.centre[2], face.normal[0],
                          face.normal[1], face.normal[2], face.area, face.points.size() / 3, face.own_node ? "part" : "glass alone");
            std::cout << path.str() << '\t' << face.name << line << '\n';
        }
        if (const auto parted = assets::part_mirrors(loaded.model, found)) std::cout << path.str() << "\t" << parted << " of these nodes hold more than mirrors: the rest goes to a node of its own\n";
    }
    std::cout << shapes.size() << " shapes, " << with << " with mirrors, " << faces << " faces, " << folders.size() << " folders\n";
    return 0;
}

// Where an image of a shape is: beside it, its TEXTURES, its parent's TEXTURES.
[[nodiscard]] std::optional<core::VirtualPath> find_texture(const core::Vfs& vfs, const core::VirtualPath& shape, const std::string& image) {
    auto name = image;
    std::replace(name.begin(), name.end(), '\\', '/');
    const auto folder = shape.parent();
    std::vector<std::optional<core::VirtualPath>> candidates{folder.resolve(name)};
    if (const auto textures = folder.resolve(std::string_view("TEXTURES"))) candidates.push_back(textures->resolve(name));
    if (const auto textures = folder.parent().resolve(std::string_view("TEXTURES"))) candidates.push_back(textures->resolve(name));
    for (const auto& candidate : candidates) {
        if (!candidate) continue;
        const auto modern = candidate->with_extension(".ktx2");
        if (vfs.exists(modern)) return modern;
        if (vfs.exists(*candidate)) return candidate;
    }
    return std::nullopt;
}

// The glTF file being written: its JSON parts and its binary buffer.
struct Gltf {
    std::string buffer;
    std::vector<std::string> buffer_views, accessors, meshes, nodes, materials, textures, images;

    std::size_t view(const void* data, const std::size_t bytes, const int target) {
        while (buffer.size() % 4 != 0) buffer.push_back('\0');
        const auto offset = buffer.size();
        buffer.append(static_cast<const char*>(data), bytes);
        std::ostringstream out;
        out << "{\"buffer\":0,\"byteOffset\":" << offset << ",\"byteLength\":" << bytes;
        if (target) out << ",\"target\":" << target;
        out << "}";
        buffer_views.push_back(out.str());
        return buffer_views.size() - 1;
    }
    std::size_t accessor(const std::size_t view, const std::size_t count, const char* type, const int component, const std::string& bounds = {}) {
        std::ostringstream out;
        out << "{\"bufferView\":" << view << ",\"componentType\":" << component << ",\"count\":" << count << ",\"type\":\"" << type << "\""
            << bounds << "}";
        accessors.push_back(out.str());
        return accessors.size() - 1;
    }
};

[[nodiscard]] std::string join(const std::vector<std::string>& items) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) out += (i ? "," : "") + items[i];
    return out;
}

[[nodiscard]] std::string num(const double value) {
    return json5::number(value, true);
}

// RTS's defaults for the material's numbers (renderer/pbr.hpp), a starting point.
[[nodiscard]] float rts_roughness(const std::int32_t light_material) {
    if (light_material == -6) return 0.5f;
    if (light_material == -7) return 0.35f;
    return 1.0f;
}

// What the export is doing, as it goes (testers 2026-11-22: a big shape
// took a minute without a word and looked hung): each step with the
// seconds since the start.
class Progress {
public:
    explicit Progress(const bool quiet = false) : quiet_(quiet) {}

    void step(const std::string& what) const {
        if (quiet_) return;
        const std::chrono::duration<double> since = std::chrono::steady_clock::now() - start_;
        char time[32];
        std::snprintf(time, sizeof time, "[%5.1f s] ", since.count());
        std::cout << time << what << std::endl;
    }

private:
    bool quiet_ = false;
    std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
};

// The path of `to` relative to the folder `from_folder` (both virtual), as
// glTF image URIs write it (`../GLOBAL/TEXTURES/foo.ktx2`).
[[nodiscard]] std::string relative_virtual(const core::VirtualPath& from_folder, const core::VirtualPath& to) {
    const auto split = [](const std::string& text) {
        std::vector<std::string> parts;
        std::size_t at = 0;
        while (at < text.size()) {
            const auto slash = text.find('/', at);
            const auto end = slash == std::string::npos ? text.size() : slash;
            if (end > at) parts.push_back(text.substr(at, end - at));
            at = end + 1;
        }
        return parts;
    };
    const auto from = split(from_folder.str());
    const auto into = split(to.str());
    std::size_t common = 0;
    while (common < from.size() && common < into.size() && core::fold_case(from[common]) == core::fold_case(into[common])) ++common;
    std::string out;
    for (std::size_t i = common; i < from.size(); ++i) out += "../";
    for (std::size_t i = common; i < into.size(); ++i) {
        if (i > common) out += "/";
        out += into[i];
    }
    return out;
}

// The texture of the shape for reference mode: its staged/VFS KTX2 when
// there is one, else the original image beside the shape or its TEXTURES
// (PNG/JPEG/BMP/TGA, or ACE for one the conversion could not make).
[[nodiscard]] std::optional<core::VirtualPath> find_reference_texture(const core::Vfs& vfs, const core::VirtualPath& shape,
                                                                      const std::string& image, const fs::path* staged,
                                                                      bool& is_ktx2) {
    auto name = image;
    std::replace(name.begin(), name.end(), '\\', '/');
    const auto folder = shape.parent();
    std::vector<std::optional<core::VirtualPath>> candidates{folder.resolve(name)};
    if (const auto textures = folder.resolve(std::string_view("TEXTURES"))) candidates.push_back(textures->resolve(name));
    if (const auto textures = folder.parent().resolve(std::string_view("TEXTURES"))) candidates.push_back(textures->resolve(name));
    std::error_code error;
    const auto there = [&](const core::VirtualPath& p) {
        return staged ? fs::is_regular_file(*staged / from_utf8(p.str()), error) : vfs.exists(p);
    };
    for (const auto& candidate : candidates) {
        if (!candidate) continue;
        const auto modern = core::fold_case(candidate->extension()) == ".ktx2" ? *candidate : candidate->with_extension(".ktx2");
        if (there(modern)) {
            is_ktx2 = true;
            return modern;
        }
        if (core::fold_case(candidate->extension()) != ".ktx2" && (there(*candidate) || vfs.exists(*candidate))) {
            is_ktx2 = false;
            return *candidate;
        }
    }
    return std::nullopt;
}

int export_shape(const fs::path& file, fs::path out_folder, const bool ktx2, core::Vfs* shared_vfs = nullptr,
                 const fs::path* shared_root = nullptr, const bool reference_ktx2 = false, const bool quiet = false,
                 const fs::path* staged_textures = nullptr) {
    const Progress progress(quiet);
    std::error_code error;
    const auto absolute = fs::absolute(file, error);
    if (!fs::is_regular_file(absolute, error)) {
        std::cerr << "openrts-shape: no file " << utf8(file) << '\n';
        return 1;
    }
    // The installation the shape is in, as the game mounts it; else its
    // folder's parent (TEXTURES beside the shape's folder).
    core::Vfs local_vfs;
    const core::Vfs* vfs = shared_vfs ? shared_vfs : &local_vfs;
    fs::path root;
    if (shared_vfs && shared_root) {
        root = *shared_root;
    } else if (const auto installation = core::find_installation_root(absolute.parent_path())) {
        root = *installation;
        progress.step("Reading the installation's file list: " + utf8(root));
        core::mount_installation(local_vfs, root, core::load_installation_config(root));
    } else {
        progress.step("Not in an installation: textures from " + utf8(absolute.parent_path().parent_path()));
        root = absolute.parent_path().parent_path();
        local_vfs.mount_directory(root, {});
        local_vfs.build_index();
    }
    auto relative = absolute.lexically_relative(root);
    if (relative.empty() || *relative.begin() == "..") relative = fs::relative(absolute, root, error);
    const auto shape = core::VirtualPath::parse(utf8(relative.generic_u8string() == u8"" ? absolute.filename() : relative));
    if (!shape) {
        std::cerr << "openrts-shape: " << utf8(absolute) << " is not inside " << utf8(root) << '\n';
        return 1;
    }
    progress.step("Reading the shape " + shape->str());
    const auto body = formats::load_binary_shape_body(*vfs, *shape);
    if (!body.ok()) {
        std::cerr << "openrts-shape: " << shape->str() << ": " << body.error << '\n';
        return 1;
    }
    const auto model = formats::parse_binary_shape_model(*body.body);
    if (!model.ok()) {
        std::cerr << "openrts-shape: " << shape->str() << ": " << model.error << '\n';
        return 1;
    }
    progress.step("The shape read: " + std::to_string(model.images.size()) + " images");
    if (out_folder.empty()) out_folder = absolute.parent_path() / (absolute.stem().u8string() + u8"_gltf");
    fs::create_directories(out_folder, error);
    if (error) {
        std::cerr << "openrts-shape: cannot make " << utf8(out_folder) << '\n';
        return 1;
    }
    const auto name = utf8(absolute.stem());
    Gltf gltf;
    bool basis_used = ktx2;
    const auto signatures = formats::primitive_signatures(model);

    // Images: each texture once, as PNG or KTX2 (--ktx2).
    std::map<std::uint32_t, std::size_t> image_texture; // shape image -> glTF texture
    const auto texture_of = [&](const std::uint32_t image) -> std::optional<std::size_t> {
        if (const auto it = image_texture.find(image); it != image_texture.end()) return it->second;
        if (image >= model.images.size()) return std::nullopt;
        const auto image_name = model.images[image].generic_string();
        if (reference_ktx2) {
            bool is_ktx2 = false;
            const auto tex = find_reference_texture(*vfs, *shape, image_name, staged_textures, is_ktx2);
            auto logical = image_name;
            std::replace(logical.begin(), logical.end(), '\\', '/');
            const auto slash = logical.rfind('/');
            if (slash != std::string::npos) logical.erase(0, slash + 1);
            if (!tex) {
                // The texture is resolved when the model loads (a route's
                // texture folders), or stays missing: keep the material's
                // reference to it.
                gltf.images.push_back("{\"uri\":" + json5::quote(logical) + ",\"name\":" + json5::quote(logical) + "}");
                gltf.textures.push_back("{\"sampler\":0,\"source\":" + std::to_string(gltf.images.size() - 1) + "}");
                image_texture[image] = gltf.textures.size() - 1;
                return gltf.textures.size() - 1;
            }
            const auto uri = relative_virtual(shape->parent(), *tex);
            if (is_ktx2) {
                basis_used = true;
                gltf.images.push_back("{\"uri\":" + json5::quote(uri) + ",\"name\":" + json5::quote(logical) + ",\"mimeType\":\"image/ktx2\"}");
                gltf.textures.push_back("{\"sampler\":0,\"extensions\":{\"KHR_texture_basisu\":{\"source\":"
                                        + std::to_string(gltf.images.size() - 1) + "}}}");
            } else {
                gltf.images.push_back("{\"uri\":" + json5::quote(uri) + ",\"name\":" + json5::quote(logical) + "}");
                gltf.textures.push_back("{\"sampler\":0,\"source\":" + std::to_string(gltf.images.size() - 1) + "}");
            }
            image_texture[image] = gltf.textures.size() - 1;
            return gltf.textures.size() - 1;
        }
        const auto path = find_texture(*vfs, *shape, image_name);
        if (!path) {
            std::cerr << "  texture not found: " << image_name << '\n';
            return std::nullopt;
        }
        progress.step("Texture " + std::to_string(image_texture.size() + 1) + ": " + path->str());
        formats::AceDecodeResult decoded;
        if (core::fold_case(path->extension()) == ".ktx2") {
            if (const auto bytes = vfs->read(*path)) decoded = formats::decode_ktx2(*bytes);
            if (!decoded.ok() && decoded.error.empty()) decoded.error = "cannot read " + path->str();
        } else {
            decoded = formats::decode_ace_rgba(*vfs, *path);
        }
        if (!decoded.ok()) {
            std::cerr << "  texture " << path->str() << ": " << decoded.error << '\n';
            return std::nullopt;
        }
        const auto stem = utf8(from_utf8(path->filename()).stem());
        if (ktx2) {
            const auto encoded = formats::encode_ktx2(*decoded.image);
            if (!encoded.ok()) {
                std::cerr << "  texture " << path->str() << ": " << encoded.error << '\n';
                return std::nullopt;
            }
            const auto modern_name = stem + ".ktx2";
            std::ofstream(out_folder / from_utf8(modern_name), std::ios::binary) << encoded.bytes;
            gltf.images.push_back("{\"uri\":" + json5::quote(modern_name) + ",\"name\":" + json5::quote(path->filename())
                                  + ",\"mimeType\":\"image/ktx2\"}");
            gltf.textures.push_back("{\"sampler\":0,\"extensions\":{\"KHR_texture_basisu\":{\"source\":"
                                    + std::to_string(gltf.images.size() - 1) + "}}}");
        } else {
            const auto png_name = stem + ".png";
            std::ofstream(out_folder / from_utf8(png_name), std::ios::binary)
                << formats::encode_png(decoded.image->width, decoded.image->height, decoded.image->pixels);
            gltf.images.push_back("{\"uri\":" + json5::quote(png_name) + ",\"name\":" + json5::quote(path->filename()) + "}");
            gltf.textures.push_back("{\"sampler\":0,\"source\":" + std::to_string(gltf.images.size() - 1) + "}");
        }
        image_texture[image] = gltf.textures.size() - 1;
        return gltf.textures.size() - 1;
    };

    // Materials: one per primitive state, unused states too (the model's
    // materials and their numbers stay 1:1).
    std::map<std::uint32_t, std::size_t> state_material;
    const auto material_of = [&](const std::uint32_t index) -> std::size_t {
        if (const auto it = state_material.find(index); it != state_material.end()) return it->second;
        const auto& state = model.primitive_states[index];
        const auto& signature = signatures[index];
        std::ostringstream out;
        const auto label = signature.name.empty() ? "prim_" + std::to_string(index) + (signature.image.empty() ? "" : "_" + signature.image)
                                                  : signature.name;
        out << "{\"name\":" << json5::quote(label) << ",\"pbrMetallicRoughness\":{";
        bool textured = false;
        if (state.texture_count > 0 && state.texture_index < model.textures.size()) {
            if (const auto texture = texture_of(model.textures[state.texture_index].image_index)) {
                out << "\"baseColorTexture\":{\"index\":" << *texture << "},";
                textured = true;
            }
        }
        (void)textured;
        out << "\"metallicFactor\":0,\"roughnessFactor\":" << num(rts_roughness(signature.light_material)) << "}";
        const bool blend = signature.shader.find("Blend") != std::string::npos;
        if (state.alpha_test_mode != 0) {
            out << ",\"alphaMode\":\"MASK\",\"alphaCutoff\":0.5";
        } else if (blend) {
            out << ",\"alphaMode\":\"BLEND\"";
        }
        // What openRTS's material files select it by.
        const auto match = formats::stable_selector(signatures, index);
        std::string selector;
        if (match.name) selector += (selector.empty() ? "" : ",") + std::string("\"name\":") + json5::quote(*match.name);
        if (match.image) selector += (selector.empty() ? "" : ",") + std::string("\"image\":") + json5::quote(*match.image);
        if (match.matrix) selector += (selector.empty() ? "" : ",") + std::string("\"matrix\":") + json5::quote(*match.matrix);
        if (match.index) selector += (selector.empty() ? "" : ",") + std::string("\"index\":") + std::to_string(*match.index);
        out << ",\"extras\":{\"openrts\":{\"shape\":" << json5::quote(shape->str()) << ",\"index\":" << index << ",\"name\":" << json5::quote(signature.name)
            << ",\"image\":" << json5::quote(signature.image) << ",\"matrix\":" << json5::quote(signature.matrix) << ",\"shader\":"
            << json5::quote(signature.shader) << ",\"light_material\":" << signature.light_material
            << ",\"flags\":" << state.flags << ",\"z_bias\":" << num(state.z_bias) << ",\"alpha_test\":" << state.alpha_test_mode
            << ",\"z_buffer\":" << state.z_buffer_mode << ",\"texture_count\":" << state.texture_count;
        const bool has_vertex_state = state.vertex_state_index >= 0 && state.vertex_state_index < model.vertex_states.size();
        if (state.texture_index < model.textures.size()) {
            const auto& texture = model.textures[state.texture_index];
            const auto filter = texture.filter_mode_index < model.filter_names.size() ? model.filter_names[texture.filter_mode_index] : std::string{};
            out << ",\"image_index\":" << texture.image_index << ",\"filter\":" << json5::quote(filter)
                << ",\"mip_bias\":" << num(texture.mipmap_lod_bias);
        }
        out << ",\"vertex_state\":" << (has_vertex_state ? 1 : 0) << ",\"matrix_index\":"
            << (has_vertex_state ? model.vertex_states[state.vertex_state_index].matrix_index : -1);
        if (has_vertex_state) {
            const auto& vertex = model.vertex_states[state.vertex_state_index];
            out << ",\"light_config\":" << vertex.light_config_index << ",\"vertex_flags\":" << vertex.flags;
        }
        out << ",\"textures\":[";
        bool first_slot = true;
        for (std::uint32_t k = 0; k < (std::max)(state.texture_count, 1u); ++k) {
            const auto at = static_cast<std::size_t>(state.texture_index) + k;
            if (at >= model.textures.size()) break;
            const auto& texture = model.textures[at];
            const auto filter = texture.filter_mode_index < model.filter_names.size() ? model.filter_names[texture.filter_mode_index] : std::string{};
            out << (first_slot ? "" : ",") << "{\"image\":" << texture.image_index << ",\"filter\":" << json5::quote(filter)
                << ",\"mip_bias\":" << num(texture.mipmap_lod_bias) << "}";
            first_slot = false;
        }
        out << "]";
        out << ",\"match\":{" << selector << "}}}}";
        gltf.materials.push_back(out.str());
        state_material[index] = gltf.materials.size() - 1;
        return gltf.materials.size() - 1;
    };

    for (std::uint32_t state_index = 0; state_index < model.primitive_states.size(); ++state_index) material_of(state_index);

    // Meshes: every distance level's primitives, by the node they hang on;
    // each primitive with its own vertices (those its triangles use) and its
    // level in extras (the LOD rule a shape's replacement keeps).
    std::map<std::int32_t, std::vector<std::string>> node_primitives;
    std::size_t triangles = 0;
    const auto add_colour = [](std::vector<float>& out, const std::uint32_t colour) {
        out.push_back(static_cast<float>((colour >> 16) & 0xFFu) / 255.0f);
        out.push_back(static_cast<float>((colour >> 8) & 0xFFu) / 255.0f);
        out.push_back(static_cast<float>(colour & 0xFFu) / 255.0f);
        out.push_back(static_cast<float>((colour >> 24) & 0xFFu) / 255.0f);
    };
    for (std::size_t draw_index = 0; draw_index < model.draws.size(); ++draw_index) {
        const auto& draw = model.draws[draw_index];
        if (draw.primitive_state_index >= model.primitive_states.size()) continue;
        const auto end = std::min<std::size_t>(std::size_t{draw.first_index} + draw.index_count, model.indices.size());
        // MSTS's z is mirrored for glTF; the triangle order is reversed to
        // keep the front face.
        constexpr bool reversed = true;
        std::map<std::uint32_t, std::uint32_t> local;
        std::vector<float> positions, normals, uvs, uvs2, colours, colours2;
        std::vector<std::uint32_t> indices;
        std::array<float, 3> low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
        for (std::size_t first = draw.first_index; first + 3 <= end; first += 3) {
            const std::array<std::size_t, 3> corners = reversed ? std::array<std::size_t, 3>{first, first + 2, first + 1}
                                                               : std::array<std::size_t, 3>{first, first + 1, first + 2};
            for (const std::size_t corner : corners) {
                const auto vertex = model.indices[corner];
                if (vertex >= model.vertices.size()) continue;
                auto [it, added] = local.emplace(vertex, static_cast<std::uint32_t>(local.size()));
                if (added) {
                    const auto& v = model.vertices[vertex];
                    const std::array<float, 3> p{v.position[0], v.position[1], -v.position[2]};
                    for (int k = 0; k < 3; ++k) {
                        positions.push_back(p[static_cast<std::size_t>(k)]);
                        low[static_cast<std::size_t>(k)] = std::min(low[static_cast<std::size_t>(k)], p[static_cast<std::size_t>(k)]);
                        high[static_cast<std::size_t>(k)] = std::max(high[static_cast<std::size_t>(k)], p[static_cast<std::size_t>(k)]);
                    }
                    std::array<float, 3> n{v.normal[0], v.normal[1], -v.normal[2]};
                    const auto length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                    if (length > 1e-6f) {
                        for (auto& c : n) c /= length;
                    } else if (!reference_ktx2) {
                        n = {0.0f, 1.0f, 0.0f};
                    }
                    normals.insert(normals.end(), n.begin(), n.end());
                    uvs.push_back(v.uv[0]);
                    uvs.push_back(v.uv[1]);
                    uvs2.push_back(v.uv2[0]);
                    uvs2.push_back(v.uv2[1]);
                    add_colour(colours, v.colour1);
                    add_colour(colours2, v.colour2);
                }
                indices.push_back(it->second);
            }
        }
        if (indices.empty()) continue;
        triangles += indices.size() / 3;
        const auto count = positions.size() / 3;
        const std::string bounds = ",\"min\":[" + num(low[0]) + "," + num(low[1]) + "," + num(low[2]) + "],\"max\":[" + num(high[0]) + ","
            + num(high[1]) + "," + num(high[2]) + "]";
        const auto position = gltf.accessor(gltf.view(positions.data(), positions.size() * 4, 34962), count, "VEC3", 5126, bounds);
        const auto normal = gltf.accessor(gltf.view(normals.data(), normals.size() * 4, 34962), count, "VEC3", 5126);
        const auto uv = gltf.accessor(gltf.view(uvs.data(), uvs.size() * 4, 34962), count, "VEC2", 5126);
        const auto uv2 = gltf.accessor(gltf.view(uvs2.data(), uvs2.size() * 4, 34962), count, "VEC2", 5126);
        const auto colour = gltf.accessor(gltf.view(colours.data(), colours.size() * 4, 34962), count, "VEC4", 5126);
        const auto colour2 = gltf.accessor(gltf.view(colours2.data(), colours2.size() * 4, 34962), count, "VEC4", 5126);
        const auto index = gltf.accessor(gltf.view(indices.data(), indices.size() * 4, 34963), indices.size(), "SCALAR", 5125);
        std::ostringstream out;
        out << "{\"attributes\":{\"POSITION\":" << position << ",\"NORMAL\":" << normal << ",\"TEXCOORD_0\":" << uv;
        if (model.second_uv) out << ",\"TEXCOORD_1\":" << uv2;
        out << ",\"COLOR_0\":" << colour << ",\"_ORTS_COLOR2\":" << colour2 << "},\"indices\":" << index
            << ",\"material\":" << material_of(draw.primitive_state_index) << ",\"extras\":{\"openrts\":{\"level\":" << int(draw.level)
            << ",\"order\":" << draw_index << "}}}";
        node_primitives[draw.matrix_index].push_back(out.str());
    }

    // Nodes: a node per matrix, z mirrored (S M S, S = diag(1, 1, -1)).
    std::vector<std::vector<std::size_t>> children(model.matrices.size());
    std::vector<std::size_t> roots;
    for (std::size_t i = 0; i < model.matrices.size(); ++i) {
        const auto parent = i < model.hierarchy.size() ? model.hierarchy[i] : -1;
        if (parent >= 0 && static_cast<std::size_t>(parent) < model.matrices.size() && static_cast<std::size_t>(parent) != i) {
            children[static_cast<std::size_t>(parent)].push_back(i);
        } else {
            roots.push_back(i);
        }
    }
    for (std::size_t i = 0; i < model.matrices.size(); ++i) {
        const auto& v = model.matrices[i].values;
        // Column-major: columns (v0 v1 v2), (v3 v4 v5), (v6 v7 v8), (v9 v10 v11).
        float m[16] = {v[0], v[1], v[2], 0, v[3], v[4], v[5], 0, v[6], v[7], v[8], 0, v[9], v[10], v[11], 1};
        const float s[4] = {1, 1, -1, 1};
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) m[c * 4 + r] *= s[r] * s[c];
        }
        std::ostringstream out;
        out << "{\"name\":" << json5::quote(model.matrices[i].name.empty() ? "node_" + std::to_string(i) : model.matrices[i].name) << ",\"matrix\":[";
        for (int k = 0; k < 16; ++k) out << (k ? "," : "") << num(m[k]);
        out << "]";
        if (const auto it = node_primitives.find(static_cast<std::int32_t>(i)); it != node_primitives.end()) {
            gltf.meshes.push_back("{\"name\":" + json5::quote(model.matrices[i].name) + ",\"primitives\":[" + join(it->second) + "]}");
            out << ",\"mesh\":" << gltf.meshes.size() - 1;
        }
        if (!children[i].empty()) {
            out << ",\"children\":[";
            for (std::size_t k = 0; k < children[i].size(); ++k) out << (k ? "," : "") << children[i][k];
            out << "]";
        }
        out << "}";
        gltf.nodes.push_back(out.str());
    }
    // Primitives on no matrix: a node of their own.
    if (const auto it = node_primitives.find(-1); it != node_primitives.end()) {
        gltf.meshes.push_back("{\"name\":\"unattached\",\"primitives\":[" + join(it->second) + "]}");
        gltf.nodes.push_back("{\"name\":\"unattached\",\"mesh\":" + std::to_string(gltf.meshes.size() - 1) + "}");
        roots.push_back(gltf.nodes.size() - 1);
    }

    // Animations: each key frame's local pose, z mirrored as the nodes are,
    // with the original frame numbers (the rate and length in extras).
    const auto pose_trs = [](const formats::ShapeMatrix& matrix, float (&translation)[3], float (&rotation)[4], float (&scale)[3]) {
        const auto& v = matrix.values;
        const double s[3]{1.0, 1.0, -1.0};
        translation[0] = v[9];
        translation[1] = v[10];
        translation[2] = -v[11];
        double r[3][3];
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col) r[row][col] = s[row] * s[col] * static_cast<double>(v[col * 3 + row]);
        for (int col = 0; col < 3; ++col) {
            const double length = std::sqrt(r[0][col] * r[0][col] + r[1][col] * r[1][col] + r[2][col] * r[2][col]);
            scale[col] = static_cast<float>(length);
        }
        const double trace = r[0][0] + r[1][1] + r[2][2];
        double qw = 1.0, qx = 0.0, qy = 0.0, qz = 0.0;
        if (trace > 0.0) {
            const double k = std::sqrt(trace + 1.0) * 2.0;
            qw = 0.25 * k;
            qx = (r[2][1] - r[1][2]) / k;
            qy = (r[0][2] - r[2][0]) / k;
            qz = (r[1][0] - r[0][1]) / k;
        } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
            const double k = std::sqrt(1.0 + r[0][0] - r[1][1] - r[2][2]) * 2.0;
            qw = (r[2][1] - r[1][2]) / k;
            qx = 0.25 * k;
            qy = (r[0][1] + r[1][0]) / k;
            qz = (r[0][2] + r[2][0]) / k;
        } else if (r[1][1] > r[2][2]) {
            const double k = std::sqrt(1.0 + r[1][1] - r[0][0] - r[2][2]) * 2.0;
            qw = (r[0][2] - r[2][0]) / k;
            qx = (r[0][1] + r[1][0]) / k;
            qy = 0.25 * k;
            qz = (r[1][2] + r[2][1]) / k;
        } else {
            const double k = std::sqrt(1.0 + r[2][2] - r[0][0] - r[1][1]) * 2.0;
            qw = (r[1][0] - r[0][1]) / k;
            qx = (r[0][2] + r[2][0]) / k;
            qy = (r[1][2] + r[2][1]) / k;
            qz = 0.25 * k;
        }
        const double length = std::sqrt(qx * qx + qy * qy + qz * qz + qw * qw);
        const double qscale = length > 1e-12 ? 1.0 / length : 1.0;
        rotation[0] = static_cast<float>(qx * qscale);
        rotation[1] = static_cast<float>(qy * qscale);
        rotation[2] = static_cast<float>(qz * qscale);
        rotation[3] = static_cast<float>(qw * qscale);
    };
    std::vector<std::string> animations;
    for (std::size_t ai = 0; ai < model.animations.size(); ++ai) {
        const auto& source = model.animations[ai];
        const float rate = source.frame_rate > 0 ? static_cast<float>(source.frame_rate) : 30.0f;
        std::map<std::size_t, const formats::ShapeAnimationNode*> rotation_owner;
        for (const auto& node : source.nodes)
            if (node.matrix_index > 0 && !node.rotations.empty()) rotation_owner[static_cast<std::size_t>(node.matrix_index)] = &node;
        struct Track {
            std::size_t node;
            bool move;
            bool turn;
            bool resize;
            std::vector<std::uint32_t> frames;
        };
        std::map<std::size_t, std::set<std::uint32_t>> grouped;
        std::map<std::size_t, std::pair<bool, bool>> kinds;
        std::set<std::uint32_t> all_frames;
        for (const auto& node : source.nodes) {
            if (node.matrix_index <= 0 || static_cast<std::size_t>(node.matrix_index) >= model.matrices.size()) continue;
            const auto target = static_cast<std::size_t>(node.matrix_index);
            auto& frames = grouped[target];
            for (const auto& key : node.positions) frames.insert(key.frame);
            for (const auto& key : node.rotations) frames.insert(key.frame);
            if (frames.empty()) continue;
            kinds[target].first = kinds[target].first || !node.positions.empty();
            kinds[target].second = kinds[target].second || !node.rotations.empty();
            all_frames.insert(frames.begin(), frames.end());
        }
        std::vector<Track> tracks;
        for (const auto& [target, frames] : grouped) {
            if (frames.empty()) continue;
            const auto kind = kinds[target];
            tracks.push_back(Track{target, kind.first, kind.second, false, std::vector<std::uint32_t>(frames.begin(), frames.end())});
        }
        if (tracks.empty()) continue;
        std::map<std::uint32_t, std::vector<formats::ShapeMatrix>> poses;
        for (const auto frame : all_frames) poses.emplace(frame, formats::animate_matrices(model, ai, static_cast<float>(frame)));
        // A turn key replaces the node's basis with a unit rotation: where
        // the shape's rest node is scaled, the glTF pose needs its scale too.
        for (auto& track : tracks) {
            if (!track.turn) continue;
            const auto& v = model.matrices[track.node].values;
            float rest_scale[3];
            for (int c = 0; c < 3; ++c)
                rest_scale[c] = std::sqrt(v[c * 3] * v[c * 3] + v[c * 3 + 1] * v[c * 3 + 1] + v[c * 3 + 2] * v[c * 3 + 2]);
            for (const auto frame : track.frames) {
                float move[3], turn[4], scale[3];
                pose_trs(poses.at(frame)[track.node], move, turn, scale);
                for (int c = 0; c < 3; ++c)
                    if (std::abs(scale[c] - rest_scale[c]) > 1e-4f) track.resize = true;
            }
        }
        std::vector<std::string> channels, samplers;
        for (const auto& track : tracks) {
            std::vector<float> times;
            times.reserve(track.frames.size());
            for (const auto frame : track.frames) times.push_back(static_cast<float>(frame) / rate);
            const std::string bounds = ",\"min\":[" + num(times.front()) + "],\"max\":[" + num(times.back()) + "]";
            const auto input = gltf.accessor(gltf.view(times.data(), times.size() * 4, 0), times.size(), "SCALAR", 5126, bounds);
            const auto add_track = [&](const int kind) {
                const bool vec4 = kind == 1;
                const int each = vec4 ? 4 : 3;
                std::vector<float> values;
                values.reserve(track.frames.size() * each);
                for (const auto frame : track.frames) {
                    const auto& pose = poses.at(frame)[track.node];
                    float move[3], turn[4], scale[3];
                    pose_trs(pose, move, turn, scale);
                    if (kind == 1) {
                        // A matrix loses the sign of its quaternion; keep the
                        // shape key's sign so an ambiguous 180-degree turn
                        // interpolates the same way as the source.
                        if (const auto owner = rotation_owner.find(track.node); owner != rotation_owner.end()) {
                            float raw[4];
                            if (formats::animate_rotation(*owner->second, static_cast<float>(frame), raw)) {
                                const float unit = std::sqrt(raw[0] * raw[0] + raw[1] * raw[1] + raw[2] * raw[2] + raw[3] * raw[3]);
                                if (unit > 1e-12f) {
                                    const float shape[4]{raw[0] / unit, raw[1] / unit, -raw[2] / unit, raw[3] / unit};
                                    const float dot = shape[0] * turn[0] + shape[1] * turn[1] + shape[2] * turn[2] + shape[3] * turn[3];
                                    if (dot < 0.0f)
                                        for (auto& value : turn) value = -value;
                                }
                            }
                        }
                    }
                    const float* from = kind == 0 ? move : kind == 1 ? turn : scale;
                    values.insert(values.end(), from, from + each);
                }
                const auto output = gltf.accessor(gltf.view(values.data(), values.size() * 4, 0), track.frames.size(),
                                                  vec4 ? "VEC4" : "VEC3", 5126);
                const auto sampler = samplers.size();
                samplers.push_back("{\"input\":" + std::to_string(input) + ",\"interpolation\":\"LINEAR\",\"output\":" + std::to_string(output) + "}");
                const char* path = kind == 0 ? "translation" : kind == 1 ? "rotation" : "scale";
                channels.push_back("{\"sampler\":" + std::to_string(sampler) + ",\"target\":{\"node\":" + std::to_string(track.node) + ",\"path\":\""
                                   + path + "\"}}");
            };
            if (track.move) add_track(0);
            if (track.turn) add_track(1);
            if (track.resize) add_track(2);
        }
        if (channels.empty()) continue;
        // A malformed key list (frames repeated or out of order) can make a
        // pose jump at a frame that a strictly increasing glTF timeline
        // cannot express. Keep those keys verbatim in extras too.
        const auto increasing = [](const auto& keys) {
            for (std::size_t k = 1; k < keys.size(); ++k)
                if (keys[k].frame <= keys[k - 1].frame) return false;
            return true;
        };
        bool raw_needed = false;
        for (const auto& node : source.nodes) {
            if (node.matrix_index <= 0 || static_cast<std::size_t>(node.matrix_index) >= model.matrices.size()) continue;
            if (!increasing(node.positions) || !increasing(node.rotations)) raw_needed = true;
        }
        std::ostringstream out;
        out << "{\"name\":" << json5::quote("animation_" + std::to_string(ai)) << ",\"channels\":[" << join(channels) << "],\"samplers\":["
            << join(samplers) << "],\"extras\":{\"openrts\":{\"frame_rate\":" << num(rate)
            << ",\"frame_count\":" << source.frame_count;
        if (raw_needed) {
            out << ",\"raw_nodes\":[";
            for (std::size_t n = 0; n < source.nodes.size(); ++n) {
                const auto& node = source.nodes[n];
                out << (n ? "," : "") << "{\"name\":" << json5::quote(node.name) << ",\"matrix_index\":" << node.matrix_index << ",\"positions\":[";
                for (std::size_t k = 0; k < node.positions.size(); ++k) {
                    const auto& key = node.positions[k];
                    out << (k ? "," : "") << "[" << key.frame << "," << num(key.value[0]) << "," << num(key.value[1]) << "," << num(key.value[2]) << "]";
                }
                out << "],\"rotations\":[";
                for (std::size_t k = 0; k < node.rotations.size(); ++k) {
                    const auto& key = node.rotations[k];
                    out << (k ? "," : "") << "[" << key.frame << "," << num(key.value[0]) << "," << num(key.value[1]) << "," << num(key.value[2])
                        << "," << num(key.value[3]) << "]";
                }
                out << "]}";
            }
            out << "]";
        }
        out << "}}}";
        animations.push_back(out.str());
    }

    std::ostringstream scene_extras;
    scene_extras << ",\"extras\":{\"openrts\":{\"shape\":" << json5::quote(shape->str()) << ",\"lod_distances\":[";
    for (std::size_t k = 0; k < model.level_distances.size(); ++k) scene_extras << (k ? "," : "") << num(model.level_distances[k]);
    scene_extras << "],\"image_table\":[";
    for (std::size_t k = 0; k < model.images.size(); ++k) {
        auto image = model.images[k].string();
        for (char& c : image)
            if (c == '\\') c = '/';
        scene_extras << (k ? "," : "") << json5::quote(image);
    }
    scene_extras << "]}}";

    const auto bin_name = name + ".bin";
    std::ofstream(out_folder / from_utf8(bin_name), std::ios::binary) << gltf.buffer;
    std::ostringstream json;
    json << "{";
    if (basis_used) json << "\"extensionsUsed\":[\"KHR_texture_basisu\"],\"extensionsRequired\":[\"KHR_texture_basisu\"],";
    json << "\"asset\":{\"version\":\"2.0\",\"generator\":\"openRTS openrts-shape\"},\"scene\":0,\"scenes\":[{\"name\":" << json5::quote(name)
         << ",\"nodes\":[";
    for (std::size_t k = 0; k < roots.size(); ++k) json << (k ? "," : "") << roots[k];
    json << "]" << scene_extras.str() << "}],\"nodes\":[" << join(gltf.nodes) << "],\"meshes\":[" << join(gltf.meshes) << "],\"materials\":["
         << join(gltf.materials) << "],\"textures\":[" << join(gltf.textures) << "],\"images\":[" << join(gltf.images) << "]";
    if (!animations.empty()) json << ",\"animations\":[" << join(animations) << "]";
    json << ",\"samplers\":[{\"magFilter\":9729,\"minFilter\":9987,\"wrapS\":10497,\"wrapT\":10497}],\"accessors\":[" << join(gltf.accessors)
         << "],\"bufferViews\":[" << join(gltf.buffer_views) << "],\"buffers\":[{\"uri\":" << json5::quote(bin_name)
         << ",\"byteLength\":" << gltf.buffer.size() << "}]}\n";
    progress.step("Writing " + name + ".gltf and " + bin_name);
    std::ofstream(out_folder / from_utf8(name + ".gltf"), std::ios::binary) << json.str();
    std::cout << shape->str() << " -> " << utf8(out_folder / from_utf8(name + ".gltf")) << ": " << gltf.nodes.size() << " nodes, " << gltf.meshes.size()
              << " meshes, " << gltf.materials.size() << " materials, " << gltf.images.size() << " textures, " << triangles << " triangles, "
              << animations.size() << " animations\n";
    return 0;
}

// Exports every .s under `folder`, referring to the KTX2 textures already
// converted beside their ACE files (hybrid content). Without out_root the
// glTF goes beside its shape; with it, mirrored under out_root. One VFS
// index for the whole tree.
int export_tree(const fs::path& folder, const fs::path& out_root, const bool resume, const std::size_t shard_index = 0,
                const std::size_t shard_count = 1, const fs::path& list_file = {}) {
    std::error_code error;
    const auto absolute = fs::absolute(folder, error);
    if (!fs::is_directory(absolute, error)) {
        std::cerr << "openrts-shape: no folder " << utf8(folder) << '\n';
        return 1;
    }
    core::Vfs vfs;
    fs::path root;
    if (const auto installation = core::find_installation_root(absolute)) {
        root = *installation;
        core::mount_installation(vfs, root, core::load_installation_config(root));
    } else {
        root = absolute;
        vfs.mount_directory(root, {});
        vfs.build_index();
    }
    const fs::path stage = out_root.empty() ? fs::path{} : fs::absolute(out_root, error);
    std::vector<fs::path> files;
    if (!list_file.empty()) {
        std::ifstream list(list_file, std::ios::binary);
        if (!list) {
            std::cerr << "openrts-shape: cannot open " << utf8(list_file) << '\n';
            return 1;
        }
        std::string line;
        while (std::getline(list, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            fs::path p = from_utf8(line);
            if (p.is_relative()) p = root / p;
            if (fs::is_regular_file(p, error)) files.push_back(p);
        }
    } else {
        for (fs::recursive_directory_iterator it(absolute, error), end; !error && it != end; it.increment(error)) {
            if (!it->is_regular_file(error)) continue;
            auto extension = utf8(it->path().extension());
            for (auto& c : extension)
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (extension == ".s") files.push_back(it->path());
        }
    }
    std::sort(files.begin(), files.end());
    std::size_t exported = 0, skipped = 0, empty = 0, failed = 0;
    const auto started = std::chrono::steady_clock::now();
    for (const auto& file : files) {
        auto relative = file.lexically_relative(root);
        if (relative.empty() || *relative.begin() == "..") relative = fs::relative(file, root, error);
        if (shard_count > 1) {
            const auto text = utf8(relative.generic_u8string());
            std::uint64_t h = 1469598103934665603ull;
            for (const unsigned char c : text) {
                h ^= c;
                h *= 1099511628211ull;
            }
            if (h % shard_count != shard_index) continue;
        }
        const bool empty_shape = fs::file_size(file, error) == 0;
        fs::path out_folder = file.parent_path();
        if (!stage.empty()) {
            std::error_code rel_error;
            if (error || relative.empty() || *relative.begin() == "..") {
                std::cerr << "openrts-shape: " << utf8(file) << " is outside " << utf8(root) << '\n';
                ++failed;
                continue;
            }
            out_folder = stage / relative.parent_path();
        }
        const auto gltf = out_folder / (file.stem().u8string() + u8".gltf");
        const auto bin = out_folder / (file.stem().u8string() + u8".bin");
        if (resume && fs::is_regular_file(gltf, error) && fs::is_regular_file(bin, error)) {
            ++skipped;
            continue;
        }
        if (empty_shape) {
            auto relative_utf8 = utf8(relative.generic_u8string());
            for (char& c : relative_utf8)
                if (c == '\\') c = '/';
            const auto parsed = core::VirtualPath::parse(relative_utf8);
            if (!parsed) {
                std::cerr << "openrts-shape: " << utf8(file) << " is outside " << utf8(root) << '\n';
                ++failed;
                continue;
            }
            const auto name = utf8(file.stem());
            std::ofstream(out_folder / (file.stem().u8string() + u8".bin"), std::ios::binary);
            std::ofstream(out_folder / (file.stem().u8string() + u8".gltf"), std::ios::binary)
                << "{\"asset\":{\"version\":\"2.0\",\"generator\":\"openRTS openrts-shape\"},\"scene\":0,\"scenes\":[{\"name\":"
                << json5::quote(name) << ",\"nodes\":[],\"extras\":{\"openrts\":{\"shape\":" << json5::quote(parsed->str())
                << ",\"empty\":true}}}],\"nodes\":[]}\n";
            std::cout << parsed->str() << " -> " << utf8(gltf) << ": empty model\n";
            ++exported;
            continue;
        }
        if (export_shape(file, out_folder, false, &vfs, &root, true, true, stage.empty() ? nullptr : &stage) == 0) {
            ++exported;
        } else {
            ++failed;
            std::cerr << "openrts-shape: failed " << utf8(file) << '\n';
        }
        const auto done = exported + skipped + failed;
        if (done % 250 == 0) {
            const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
            std::cout << "export-tree: " << done << "/" << files.size() << " (" << exported << " exported, " << failed
                      << " failed) " << static_cast<int>(seconds) << " s\n" << std::flush;
        }
    }
    std::cout << "export-tree: " << exported << " exported, " << skipped << " skipped, " << empty << " empty, " << failed
              << " failed of " << files.size() << "\n";
    return failed == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    core::utf8_console();
    auto args = core::utf8_arguments(argc, argv);
    if (!args.empty()) args.erase(args.begin());
    if (args.empty() || args[0] == "--help" || args[0] == "-h") {
        usage();
        return args.empty() ? 1 : 0;
    }
    if (args[0] == "export-tree") {
        if (args.size() < 2) {
            usage();
            return 1;
        }
        fs::path out_root;
        fs::path list_file;
        bool resume = false;
        std::size_t shard_index = 0, shard_count = 1;
        for (std::size_t i = 2; i < args.size(); ++i) {
            if (args[i] == "--resume") resume = true;
            else if (args[i] == "--out-root" && i + 1 < args.size()) out_root = from_utf8(args[++i]);
            else if (args[i] == "--list" && i + 1 < args.size()) list_file = from_utf8(args[++i]);
            else if (args[i] == "--shard" && i + 2 < args.size()) {
                shard_index = static_cast<std::size_t>(std::strtoull(args[++i].c_str(), nullptr, 10));
                shard_count = static_cast<std::size_t>(std::strtoull(args[++i].c_str(), nullptr, 10));
                if (shard_count == 0 || shard_index >= shard_count) {
                    std::cerr << "openrts-shape: bad --shard\n";
                    return 1;
                }
            } else {
                std::cerr << "openrts-shape: unknown option " << args[i] << '\n';
                return 1;
            }
        }
        return export_tree(from_utf8(args[1]), out_root, resume, shard_index, shard_count, list_file);
    }
    if (args[0] == "mirrors" && args.size() == 2) return list_mirrors(from_utf8(args[1]));
    if (args[0] != "export" || args.size() < 2) {
        usage();
        return 1;
    }
    fs::path out;
    bool ktx2 = false;
    for (std::size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--out" && i + 1 < args.size()) {
            out = from_utf8(args[++i]);
        } else if (args[i] == "--ktx2") {
            ktx2 = true;
        } else {
            std::cerr << "openrts-shape: unknown option " << args[i] << '\n';
            return 1;
        }
    }
    return export_shape(from_utf8(args[1]), out, ktx2);
}
