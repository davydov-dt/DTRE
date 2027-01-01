// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openRTS's materials of a model (PBR stage 4, docs/pbr-materials.md): the
// layers over RTS's, their maps repacked for the GPU, MikkTSpace tangents.
#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/renderer/model_assets.hpp>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iostream>
#include <map>
#include <atomic>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>
#include <unordered_map>

#include <mikktspace.h>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/formats/shape_binary.hpp>
#include <openrts/renderer/pbr.hpp>
#include <openrts/ui/text.hpp>

#include "structure_surfaces.hpp"

namespace openrts::renderer {

core::VirtualPath shape_material_path(const core::VirtualPath& shape) {
    return core::VirtualPath::parse(formats::shape_material_name(shape.str())).value_or(shape);
}

formats::Material rts_material(const std::int32_t light_material) {
    const auto surface = rts_surface_material(light_material);
    formats::Material m;
    m.roughness = surface.roughness;
    m.metallic = surface.metallic;
    m.reflectance = surface.reflectance;
    m.specular = surface.specular;
    return m;
}

namespace {

// The inspector's held entries, and the last file of each read well (a file
// with an error now keeps its last good reading, docs/pbr-materials.md).
struct Store {
    std::mutex mutex;
    std::map<std::string, formats::ShapeMaterialFile> held;
    std::map<std::string, formats::ShapeMaterialFile> shape_good;
    std::map<std::string, formats::MaterialFile> texture_good;
    std::set<std::string> told; // messages printed once
    // The MATERIALS folder's files by name (named_materials), for the VFS
    // and its generation they were listed from.
    const core::Vfs* named_vfs = nullptr;
    std::uint64_t named_generation = 0;
    struct Named {
        std::string scope; // its top folder's name, folded (empty: every train)
        core::VirtualPath file;
    };
    std::map<std::string, std::vector<Named>> named; // by the file's name, folded
};

Store& store() {
    static Store s;
    return s;
}

void tell(const std::vector<std::string>& messages) {
    auto& s = store();
    const std::lock_guard lock(s.mutex);
    for (const auto& message : messages) {
        if (s.told.insert(message).second) std::cout << ui::trf("material: %s", message.c_str()) << '\n';
    }
}

// The MATERIALS folder (of the installation or a mod; docs/pbr-materials.md):
// a texture's material found by the texture's name wherever the texture
// lies, so one folder dresses every train drawing it (a snow mask for every
// ChS7) without touching the trains' folders. A file right in MATERIALS
// applies to every texture of its name; one in a folder below, only to
// those whose train folder's name holds that folder's name ("chs7":
// mdd_CHS7-016, mdd_CHS7-218...; "mdd_vl10-": the VL10s, not the VL10u's).
// With # a pattern of the whole name, # any run of characters ("mdd_CHS7-2#";
// Windows keeps * and ? out of a folder's name). The ones that apply, the
// general first.
bool name_matches(const std::string_view pattern, const std::string_view text) {
    if (pattern.find('#') == std::string_view::npos) return text.find(pattern) != std::string_view::npos;
    // A wildcard pattern, whole: # any run.
    std::size_t p = 0, t = 0, star = std::string_view::npos, from = 0;
    while (t < text.size()) {
        if (p < pattern.size() && pattern[p] != '#' && pattern[p] == text[t]) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '#') {
            star = p++;
            from = t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++from;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '#') ++p;
    return p == pattern.size();
}

std::vector<core::VirtualPath> named_materials(const core::Vfs& vfs, const std::string& name, const std::string& train_folder) {
    auto& s = store();
    const std::lock_guard lock(s.mutex);
    if (s.named_vfs != &vfs || s.named_generation != vfs.generation()) {
        s.named_vfs = &vfs;
        s.named_generation = vfs.generation();
        s.named.clear();
        if (const auto root = core::VirtualPath::parse("MATERIALS"); root && vfs.is_directory(*root)) {
            std::vector<std::pair<core::VirtualPath, std::string>> folders{{*root, std::string()}};
            while (!folders.empty()) {
                const auto [folder, scope] = folders.back();
                folders.pop_back();
                for (const auto& entry : vfs.list(folder)) {
                    if (entry.directory) {
                        folders.emplace_back(entry.path, scope.empty() ? core::fold_case(entry.path.filename()) : scope);
                    } else if (const auto file = core::fold_case(entry.path.filename()); file.ends_with(".material.json5")) {
                        s.named[file].push_back({scope, entry.path});
                    }
                }
            }
        }
    }
    std::vector<core::VirtualPath> out;
    const auto it = s.named.find(core::fold_case(name));
    if (it == s.named.end()) return out;
    const auto train = core::fold_case(train_folder);
    for (const auto& each : it->second)
        if (each.scope.empty()) out.push_back(each.file);
    for (const auto& each : it->second)
        if (!each.scope.empty() && name_matches(each.scope, train)) out.push_back(each.file);
    return out;
}

// A texture's material file: its patch (none when there is no file, or it
// has an error and was never read well).
std::optional<formats::MaterialPatch> read_texture_material(const core::Vfs& vfs, const core::VirtualPath& file,
                                                            std::vector<std::string>& messages) {
    if (!assets::exists(vfs, file)) return std::nullopt;
    const auto text = vfs.read(file);
    if (!text) {
        messages.push_back(ui::trf("%s: cannot be read", file.str().c_str()));
        return std::nullopt;
    }
    auto parsed = formats::parse_material(*text, file.str());
    messages.insert(messages.end(), parsed.warnings.begin(), parsed.warnings.end());
    auto& s = store();
    const std::lock_guard lock(s.mutex);
    if (!parsed.ok()) {
        const auto it = s.texture_good.find(file.key());
        messages.push_back(it != s.texture_good.end() ? ui::trf("%s (its last good reading kept)", parsed.error.c_str()) : parsed.error);
        if (it == s.texture_good.end()) return std::nullopt;
        return it->second.patch;
    }
    s.texture_good[file.key()] = parsed;
    return parsed.patch;
}

[[nodiscard]] std::optional<core::VirtualPath> map_path(const formats::MaterialMap& map) {
    const auto from = core::VirtualPath::parse(map.from);
    if (!from) return std::nullopt;
    auto relative = map.path;
    std::replace(relative.begin(), relative.end(), '\\', '/');
    return from->parent().resolve(relative);
}

struct Rgba {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> pixels;
};

// A map's file as RGBA8: PNG or ACE.
std::optional<Rgba> decode_map(const core::Vfs& vfs, const core::VirtualPath& file, std::string& error) {
    const auto extension = core::fold_case(file.extension());
    if (!assets::exists(vfs, file)) {
        error = file.str() + ": not found";
        return std::nullopt;
    }
    // Through openRTS's textures (a built route keeps only `<file>.orc`).
    if (extension == ".png" || extension == ".ace" || extension == ".ktx2" || extension == ".jpg" || extension == ".jpeg"
        || extension == ".tga" || extension == ".bmp") {
        auto ace = assets::load_texture_image(vfs, file);
        if (!ace.ok()) {
            error = file.str() + ": " + ace.error;
            return std::nullopt;
        }
        return Rgba{ace.image->width, ace.image->height, std::move(ace.image->pixels)};
    }
    error = file.str() + ": a map is read from PNG, JPEG, TGA, BMP, KTX2 or ACE (" + std::string(file.extension()) + " is not read yet)";
    return std::nullopt;
}

// Nearest-texel resampling to another size (maps of one material drawn at
// different sizes).
[[nodiscard]] Rgba resample(const Rgba& image, const std::uint32_t width, const std::uint32_t height) {
    if (image.width == width && image.height == height) return image;
    Rgba out{width, height, std::vector<std::uint8_t>(std::size_t{width} * height * 4)};
    for (std::uint32_t y = 0; y < height; ++y) {
        const auto sy = std::min<std::uint32_t>(image.height - 1, static_cast<std::uint32_t>((y + 0.5) * image.height / height));
        for (std::uint32_t x = 0; x < width; ++x) {
            const auto sx = std::min<std::uint32_t>(image.width - 1, static_cast<std::uint32_t>((x + 0.5) * image.width / width));
            std::copy_n(&image.pixels[(std::size_t{sy} * image.width + sx) * 4], 4, &out.pixels[(std::size_t{y} * width + x) * 4]);
        }
    }
    return out;
}

[[nodiscard]] std::shared_ptr<const formats::AceDecodeResult> finished(Rgba&& image) {
    auto result = std::make_shared<formats::AceDecodeResult>();
    formats::AceRgbaImage out;
    out.width = image.width;
    out.height = image.height;
    out.mips = formats::build_rgba_mipmaps(image.width, image.height, image.pixels);
    out.pixels = std::move(image.pixels);
    result->image = std::move(out);
    return result;
}

[[nodiscard]] std::shared_ptr<const formats::AceDecodeResult> failed(std::string error) {
    auto result = std::make_shared<formats::AceDecodeResult>();
    result->error = std::move(error);
    return result;
}

// One of a material's maps, made from its files; `note` a warning about them.
std::shared_ptr<const formats::AceDecodeResult> build_map(const core::Vfs& vfs, const MaterialMapKind kind, const formats::Material& m,
                                                          std::string& note) {
    if (auto made = make_surface_map(kind, m)) return made; // openRTS's own surfaces: no file
    std::string error;
    const auto one = [&](const formats::MaterialMap& map) -> std::optional<Rgba> {
        const auto file = map_path(map);
        if (!file) {
            error = map.from + ": \"" + map.path + "\" is not a path in the VFS";
            return std::nullopt;
        }
        return decode_map(vfs, *file, error);
    };
    // An ACE of blocks (openRTS's: openrts-ace to-ace --format bc7 / bc5 /
    // bc4) of a format the map can be sampled from as it is goes to the GPU
    // as it is: neither decoded nor compressed again at each start (since
    // 2026-11-26 every map that needs no change; the snow's before).
    const auto prebuilt = [&](const formats::MaterialMap& map,
                              const std::initializer_list<formats::BlockFormat> allowed) -> std::shared_ptr<const formats::AceDecodeResult> {
        const auto file = map_path(map);
        if (!file) return nullptr;
        const auto extension = core::fold_case(file->extension());
        if (extension != ".ace" && extension != ".ktx2") return nullptr;
        auto ace = assets::load_texture_image(vfs, *file);
        if (!ace.ok() || ace.image->blocks.empty()) return nullptr;
        if (allowed.size() > 0 && std::find(allowed.begin(), allowed.end(), ace.image->block_format) == allowed.end()) return nullptr;
        return std::make_shared<formats::AceDecodeResult>(std::move(ace));
    };
    using formats::BlockFormat;
    switch (kind) {
    case MaterialMapKind::base_color:
    case MaterialMapKind::emissive: {
        if (auto ready = prebuilt(kind == MaterialMapKind::base_color ? *m.base_color : *m.emissive, {})) return ready;
        auto image = one(kind == MaterialMapKind::base_color ? *m.base_color : *m.emissive);
        if (!image) return failed(error);
        return finished(std::move(*image));
    }
    case MaterialMapKind::snow: {
        // As painted: the snow's colour and where it lies (alpha). An ACE of
        // blocks (an openRTS BC7 one: openrts-ace to-ace --format bc7) goes
        // to the GPU as it is, not compressed again at each start.
        if (auto ready = prebuilt(*m.snow, {})) return ready;
        auto image = one(*m.snow);
        if (!image) return failed(error);
        return finished(std::move(*image));
    }
    case MaterialMapKind::mask: {
        // Each channel a layer's weight, read as stored (no gamma); blocks
        // as they are (BC7 for four channels, BC1 for three).
        if (auto ready = prebuilt(*m.mask, {})) return ready;
        auto image = one(*m.mask);
        if (!image) return failed(error);
        return finished(std::move(*image));
    }
    case MaterialMapKind::normal: {
        // Its x and y (the shader makes z): BC5's red and green, or BC7's.
        if (m.normal_y == formats::NormalY::up) {
            if (auto ready = prebuilt(*m.normal, {BlockFormat::bc5, BlockFormat::bc7})) return ready;
        }
        auto image = one(*m.normal);
        if (!image) return failed(error);
        for (std::size_t i = 0; i < image->pixels.size(); i += 4) {
            if (m.normal_y == formats::NormalY::down) image->pixels[i + 1] = static_cast<std::uint8_t>(255 - image->pixels[i + 1]);
            image->pixels[i + 3] = 255;
        }
        return finished(std::move(*image));
    }
    case MaterialMapKind::height: {
        // Its red (a grey image's level) in every channel; the shader reads
        // the red alone, so any blocks will do (BC4 the least).
        if (auto ready = prebuilt(*m.height, {})) return ready;
        auto image = one(*m.height);
        if (!image) return failed(error);
        for (std::size_t i = 0; i < image->pixels.size(); i += 4) {
            image->pixels[i + 1] = image->pixels[i + 2] = image->pixels[i];
            image->pixels[i + 3] = 255;
        }
        return finished(std::move(*image));
    }
    case MaterialMapKind::orm: {
        // One packed map in ORM's order, nothing else: as it is.
        if (m.orm && !m.ao_map && !m.roughness_map && !m.metallic_map && m.layout == formats::OrmLayout::orm) {
            if (auto ready = prebuilt(*m.orm, {BlockFormat::bc7, BlockFormat::bc3, BlockFormat::bc2})) return ready;
        }
        std::optional<Rgba> packed, ao, roughness, metallic;
        if (m.orm && !(packed = one(*m.orm))) return failed(error);
        if (m.ao_map && !(ao = one(*m.ao_map))) return failed(error);
        if (m.roughness_map && !(roughness = one(*m.roughness_map))) return failed(error);
        if (m.metallic_map && !(metallic = one(*m.metallic_map))) return failed(error);
        std::uint32_t width = 0, height = 0;
        for (const auto* each : {&packed, &ao, &roughness, &metallic}) {
            if (*each) {
                width = std::max(width, (*each)->width);
                height = std::max(height, (*each)->height);
            }
        }
        if (width == 0 || height == 0) return failed("an ORM map without files");
        Rgba out{width, height, std::vector<std::uint8_t>(std::size_t{width} * height * 4, 255)};
        const auto texels = std::size_t{width} * height;
        if (packed) {
            const auto image = resample(*packed, width, height);
            for (std::size_t i = 0; i < texels; ++i) {
                const auto* in = &image.pixels[i * 4];
                auto* o = &out.pixels[i * 4];
                switch (m.layout) {
                case formats::OrmLayout::orm: o[0] = in[0], o[1] = in[1], o[2] = in[2]; break;
                case formats::OrmLayout::mrao: o[0] = in[2], o[1] = in[1], o[2] = in[0]; break;
                case formats::OrmLayout::hdrp_mask: o[0] = in[1], o[1] = static_cast<std::uint8_t>(255 - in[3]), o[2] = in[0]; break;
                }
            }
        }
        const auto channel = [&](const std::optional<Rgba>& single, const int target) {
            if (!single) return;
            const auto image = resample(*single, width, height);
            for (std::size_t i = 0; i < texels; ++i) out.pixels[i * 4 + target] = image.pixels[i * 4];
        };
        // A roughness map whose red is black all over while its other
        // channels are not: a packed map named as a single one (Trainz's
        // _p: metallic, roughness, occlusion), every texel a mirror.
        if (roughness && m.roughness_map) {
            int red = 0, rest_low = 255, rest_high = 0;
            for (std::size_t i = 0; i < roughness->pixels.size(); i += 4) {
                red = (std::max)(red, static_cast<int>(roughness->pixels[i]));
                for (int c = 1; c < 3; ++c) {
                    rest_low = (std::min)(rest_low, static_cast<int>(roughness->pixels[i + c]));
                    rest_high = (std::max)(rest_high, static_cast<int>(roughness->pixels[i + c]));
                }
            }
            if (red <= 3 && rest_high - rest_low > 16)
                note = m.roughness_map->from + ": warning: the roughness map \"" + m.roughness_map->path
                       + "\" has its red 0 everywhere (a mirror) and its other channels not: a packed map? Then orm: \""
                       + m.roughness_map->path + "\" with its layout (Trainz's _p: layout: \"mrao\")";
        }
        channel(ao, 0);
        channel(roughness, 1);
        channel(metallic, 2);
        return finished(std::move(out));
    }
    }
    return failed("unknown map");
}

[[nodiscard]] std::string map_key(const MaterialMapKind kind, const formats::Material& m) {
    const auto file = [](const std::optional<formats::MaterialMap>& map) {
        if (!map) return std::string("-");
        const auto path = map_path(*map);
        return path ? path->key() : map->path;
    };
    switch (kind) {
    case MaterialMapKind::base_color: return "material base " + file(m.base_color);
    case MaterialMapKind::emissive: return "material emissive " + file(m.emissive);
    case MaterialMapKind::normal: return std::string("material normal ") + formats::normal_y_name(m.normal_y) + " " + file(m.normal);
    case MaterialMapKind::height: return "material height " + file(m.height);
    case MaterialMapKind::snow: return "material snow " + file(m.snow);
    case MaterialMapKind::mask: return "material mask " + file(m.mask);
    case MaterialMapKind::orm:
        return std::string("material orm ") + formats::layout_name(m.layout) + " " + file(m.orm) + " " + file(m.ao_map) + " "
            + file(m.roughness_map) + " " + file(m.metallic_map);
    }
    return {};
}

// MikkTSpace over the triangles of the primitives with a normal map. Their
// texture coordinates with v up (1 - v), as Blender and Substance bake: the
// bitangent then points up the image, as a normal map's green.
struct Tangents {
    const assets::Model* model = nullptr;
    std::vector<std::uint32_t> faces;            // each triangle's first index in model->indices
    std::vector<std::uint8_t> second;            // each triangle's normal map on the second UV set
    std::vector<std::array<float, 4>> corners;   // MikkTSpace's tangent of each corner (faces x 3)

    [[nodiscard]] const formats::ShapeMeshVertex& vertex(const int face, const int corner) const {
        return model->vertices[model->indices[faces[static_cast<std::size_t>(face)] + static_cast<std::uint32_t>(corner)]];
    }
};

int mikk_faces(const SMikkTSpaceContext* context) {
    return static_cast<int>(static_cast<const Tangents*>(context->m_pUserData)->faces.size());
}
int mikk_corners(const SMikkTSpaceContext*, const int) {
    return 3;
}
void mikk_position(const SMikkTSpaceContext* context, float out[], const int face, const int corner) {
    const auto& v = static_cast<const Tangents*>(context->m_pUserData)->vertex(face, corner);
    out[0] = v.position[0], out[1] = v.position[1], out[2] = v.position[2];
}
void mikk_normal(const SMikkTSpaceContext* context, float out[], const int face, const int corner) {
    const auto& v = static_cast<const Tangents*>(context->m_pUserData)->vertex(face, corner);
    out[0] = v.normal[0], out[1] = v.normal[1], out[2] = v.normal[2];
}
void mikk_uv(const SMikkTSpaceContext* context, float out[], const int face, const int corner) {
    const auto& t = *static_cast<const Tangents*>(context->m_pUserData);
    const auto& v = t.vertex(face, corner);
    const auto* uv = t.second[static_cast<std::size_t>(face)] ? v.uv2 : v.uv;
    out[0] = uv[0], out[1] = 1.0f - uv[1];
}
void mikk_set(const SMikkTSpaceContext* context, const float tangent[], const float sign, const int face, const int corner) {
    auto& t = *static_cast<Tangents*>(context->m_pUserData);
    t.corners[static_cast<std::size_t>(face) * 3 + static_cast<std::size_t>(corner)] = {tangent[0], tangent[1], tangent[2],
                                                                                       sign < 0.0f ? -1.0f : 1.0f};
}


// all_material_maps(): 0 all (nothing said), 1 the base colours' alone (a
// renderer for the RTS path made), 2 all for good (the experimental path).
std::atomic<int> material_maps_mode{0};

// Decoded maps shared while any loaded model holds one: a rail's maps are
// the same for hundreds of track shapes, and each decoded its own copy
// while it waited to be made (the streamer's loads have no batch cache).
// Weak: the GPU's texture cache holds the made ones.
std::mutex held_maps_mutex;
std::unordered_map<std::string, std::weak_ptr<const formats::AceDecodeResult>> held_maps;
std::size_t held_maps_added = 0;

std::shared_ptr<const formats::AceDecodeResult> held_map(const std::string& key) {
    const std::lock_guard lock(held_maps_mutex);
    const auto it = held_maps.find(key);
    return it == held_maps.end() ? nullptr : it->second.lock();
}

// The one held already (another loading thread decoded it meanwhile), or
// `image` kept for the others.
std::shared_ptr<const formats::AceDecodeResult> hold_map(const std::string& key, std::shared_ptr<const formats::AceDecodeResult> image) {
    const std::lock_guard lock(held_maps_mutex);
    auto& slot = held_maps[key];
    if (auto held = slot.lock()) return held;
    slot = image;
    // The expired ones out now and then.
    if (++held_maps_added % 256 == 0) std::erase_if(held_maps, [](const auto& entry) { return entry.second.expired(); });
    return image;
}

} // namespace

MaterialTangents make_material_tangents(assets::Model& model, const std::vector<bool>& normal_mapped, const std::vector<bool>& second_uv) {
    MaterialTangents result;
    Tangents tangents{.model = &model};
    for (const auto& draw : model.draws) {
        if (draw.material >= normal_mapped.size() || !normal_mapped[draw.material]) continue;
        // The normal map's UV set: the tangents follow its image.
        const bool second = model.second_uv && draw.material < second_uv.size() && second_uv[draw.material];
        const auto end = std::min<std::size_t>(std::size_t{draw.first_index} + draw.index_count, model.indices.size());
        for (std::size_t first = draw.first_index; first + 3 <= end; first += 3) {
            const auto a = model.indices[first], b = model.indices[first + 1], c = model.indices[first + 2];
            if (a >= model.vertices.size() || b >= model.vertices.size() || c >= model.vertices.size()) continue;
            const auto& va = second ? model.vertices[a].uv2 : model.vertices[a].uv;
            const auto& vb = second ? model.vertices[b].uv2 : model.vertices[b].uv;
            const auto& vc = second ? model.vertices[c].uv2 : model.vertices[c].uv;
            const auto area = (vb[0] - va[0]) * (vc[1] - va[1]) - (vc[0] - va[0]) * (vb[1] - va[1]);
            if (std::abs(area) < 1e-12f) {
                ++result.degenerate; // no tangent from it: the normal map left off there
                continue;
            }
            tangents.faces.push_back(static_cast<std::uint32_t>(first));
            tangents.second.push_back(second ? 1 : 0);
        }
    }
    if (tangents.faces.empty()) return result;
    tangents.corners.assign(tangents.faces.size() * 3, {0.0f, 0.0f, 0.0f, 0.0f});
    SMikkTSpaceInterface interface{};
    interface.m_getNumFaces = mikk_faces;
    interface.m_getNumVerticesOfFace = mikk_corners;
    interface.m_getPosition = mikk_position;
    interface.m_getNormal = mikk_normal;
    interface.m_getTexCoord = mikk_uv;
    interface.m_setTSpaceBasic = mikk_set;
    SMikkTSpaceContext context{.m_pInterface = &interface, .m_pUserData = &tangents};
    if (!genTangSpaceDefault(&context)) {
        result.failed = true;
        return result;
    }
    // Each vertex takes its corners' tangent; one whose corners differ (a
    // mirrored UV seam, faces of both hands on a welded vertex) gets a copy
    // for the others, as MikkTSpace means its vertices to be split.
    result.tangents.assign(model.vertices.size(), {0.0f, 0.0f, 0.0f, 0.0f});
    std::vector<std::uint8_t> written(model.vertices.size(), 0);
    std::map<std::pair<std::uint32_t, std::array<int, 4>>, std::uint32_t> copies;
    const auto same = [](const std::array<float, 4>& a, const std::array<float, 4>& b) {
        return std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]) < 1e-3f && a[3] == b[3];
    };
    for (std::size_t f = 0; f < tangents.faces.size(); ++f) {
        for (std::uint32_t corner = 0; corner < 3; ++corner) {
            auto& index = model.indices[tangents.faces[f] + corner];
            const auto& tangent = tangents.corners[f * 3 + corner];
            if (!written[index]) {
                result.tangents[index] = tangent;
                written[index] = 1;
                continue;
            }
            if (same(result.tangents[index], tangent)) continue;
            const std::array<int, 4> quantized{static_cast<int>(std::lround(tangent[0] * 1000.0f)), static_cast<int>(std::lround(tangent[1] * 1000.0f)),
                                               static_cast<int>(std::lround(tangent[2] * 1000.0f)), static_cast<int>(tangent[3])};
            const auto key = std::pair{index, quantized};
            if (const auto it = copies.find(key); it != copies.end()) {
                index = it->second;
                continue;
            }
            const auto copy = static_cast<std::uint32_t>(model.vertices.size());
            model.vertices.push_back(model.vertices[index]);
            result.tangents.push_back(tangent);
            written.push_back(1);
            copies.emplace(key, copy);
            index = copy;
            ++result.split;
        }
    }
    return result;
}

void hold_shape_material(const core::VirtualPath& shape, std::optional<formats::ShapeMaterialFile> data) {
    auto& s = store();
    const std::lock_guard lock(s.mutex);
    if (data) {
        s.held[shape.key()] = std::move(*data);
    } else {
        s.held.erase(shape.key());
    }
}

formats::ShapeMaterialFile find_shape_material(const core::Vfs& vfs, const core::VirtualPath& shape, bool* held) {
    if (held) *held = false;
    auto& s = store();
    {
        const std::lock_guard lock(s.mutex);
        if (const auto it = s.held.find(shape.key()); it != s.held.end()) {
            if (held) *held = true;
            return it->second;
        }
    }
    const auto file = shape_material_path(shape);
    if (!assets::exists(vfs, file)) return {};
    const auto text = vfs.read(file);
    if (!text) return {.error = file.str() + ": cannot be read"};
    auto parsed = formats::parse_shape_material(*text, file.str());
    const std::lock_guard lock(s.mutex);
    if (!parsed.ok()) {
        if (const auto it = s.shape_good.find(file.key()); it != s.shape_good.end()) {
            auto kept = it->second;
            kept.warnings.push_back(parsed.error + " (its last good reading kept)");
            return kept;
        }
        return parsed;
    }
    s.shape_good[file.key()] = parsed;
    return parsed;
}

bool all_material_maps() noexcept {
    static const bool extras_always = [] {
        const char* value = std::getenv("OPENRTS_MODEL_EXTRAS");
        return value != nullptr && std::string_view{value} == "always";
    }();
    return extras_always || material_maps_mode.load(std::memory_order_relaxed) != 1;
}

void rts_path_material_maps() noexcept {
    int unsaid = 0;
    material_maps_mode.compare_exchange_strong(unsaid, 1);
}

void all_material_maps_wanted() noexcept { material_maps_mode.store(2); }

void load_model_materials(const core::Vfs& vfs, StreamedModelAsset& asset, TextureDecodeCache* cache) {
    auto& model = asset.model;
    if (!model.ok()) return;
    const bool all_maps = all_material_maps();
    std::vector<std::string> messages;

    // The texture files' layers, by image: beside the texture, and beside
    // its night or season variant when that is what is drawn.
    std::vector<std::vector<std::pair<formats::MaterialLayer, formats::MaterialPatch>>> by_image(model.images.size());
    for (std::size_t i = 0; i < model.images.size() && i < asset.textures.size(); ++i) {
        const auto& texture = asset.textures[i];
        if (!texture.source_path) continue;
        const auto& source = *texture.source_path;
        auto folder = source.parent();
        bool variant = false;
        const auto folder_name = core::fold_case(folder.filename());
        for (const auto& each : asset.texture_folders) {
            if (core::fold_case(each) == folder_name) {
                variant = true;
                break;
            }
        }
        const auto name = formats::texture_material_name(source.filename());
        const auto base_folder = variant ? folder.parent() : folder;
        // MATERIALS by the texture's name (its train folder: the one in
        // TRAINS/TRAINSET, else its own), under the one beside it. Not for
        // a season's own image (WINTER\, SNOW\...: the snow on it), which
        // keeps its look: until 2026-11-26 the PBR rails (openrts-rails)
        // put the summer's rails over the winter's snow.
        if (!variant || folder_name == "night") {
            std::string train = std::string(base_folder.filename());
            for (auto up = base_folder; !up.str().empty(); up = up.parent()) {
                if (core::fold_case(up.parent().filename()) == "trainset") {
                    train = std::string(up.filename());
                    break;
                }
                if (up.parent().str() == up.str()) break;
            }
            for (const auto& file : named_materials(vfs, name, train)) {
                asset.material_files.push_back(file);
                if (auto patch = read_texture_material(vfs, file, messages)) by_image[i].emplace_back(formats::MaterialLayer::texture, std::move(*patch));
            }
        }
        if (const auto file = base_folder.resolve(std::string_view(name))) {
            asset.material_files.push_back(*file);
            if (auto patch = read_texture_material(vfs, *file, messages)) {
                // A season's own image (WINTER\, SNOW\...) keeps its colour:
                // the material beside the summer texture gives it the rest
                // (roughness, normal, relief), never the summer's picture
                // nor its tint (testers 2026-12-19: a route's own switch
                // textures with a material stayed summer in the winter).
                if (variant && folder_name != "night") {
                    patch->base_color.reset();
                    patch->base_color_factor.reset();
                }
                if (!patch->empty()) by_image[i].emplace_back(formats::MaterialLayer::texture, std::move(*patch));
            }
        }
        if (variant) {
            if (const auto file = folder.resolve(std::string_view(name))) {
                asset.material_files.push_back(*file);
                if (auto patch = read_texture_material(vfs, *file, messages))
                    by_image[i].emplace_back(formats::MaterialLayer::texture_variant, std::move(*patch));
            }
        }
    }

    // The shape's entries.
    bool held = false;
    const auto shape_file = find_shape_material(vfs, asset.source_path, &held);
    if (!shape_file.ok()) messages.push_back(shape_file.error);
    messages.insert(messages.end(), shape_file.warnings.begin(), shape_file.warnings.end());
    const auto signatures = assets::material_signatures(model);
    std::vector<std::vector<std::size_t>> entries_of(model.materials.size()); // entries applying to each, in order
    if (!shape_file.empty()) {
        std::vector<std::string> selection;
        const auto chosen = formats::select_primitives(signatures, shape_file, selection);
        for (auto& each : selection) messages.push_back(shape_material_path(asset.source_path).str() + ": " + each);
        for (std::size_t e = 0; e < chosen.size(); ++e) {
            for (const auto index : chosen[e]) {
                if (index < entries_of.size()) entries_of[index].push_back(e);
            }
        }
    }

    // The model's own (a glTF's metallic-roughness): its maps named from
    // the model's file.
    std::vector<formats::MaterialPatch> own(model.material_patches.size());
    for (std::size_t p = 0; p < own.size(); ++p) {
        own[p] = model.material_patches[p];
        for (auto* map : {&own[p].base_color, &own[p].orm, &own[p].ao_map, &own[p].roughness_map, &own[p].metallic_map, &own[p].normal,
                          &own[p].emissive, &own[p].height, &own[p].snow, &own[p].mask})
            if (*map && (*map)->from.empty()) (*map)->from = asset.source_path.str();
    }
    const bool any = std::any_of(by_image.begin(), by_image.end(), [](const auto& layers) { return !layers.empty(); })
        || std::any_of(entries_of.begin(), entries_of.end(), [](const auto& list) { return !list.empty(); })
        || std::any_of(own.begin(), own.end(), [](const auto& patch) { return !patch.empty(); });
    if (any) {
        asset.materials.resize(model.materials.size());
        std::map<std::string, std::int32_t> map_index;
        const auto add_map = [&](const MaterialMapKind kind, const formats::Material& m) -> std::int32_t {
            const auto key = map_key(kind, m);
            if (const auto it = map_index.find(key); it != map_index.end()) return it->second;
            // The maps' files are dependencies whether they load or not.
            for (const auto* map : {&m.base_color, &m.orm, &m.ao_map, &m.roughness_map, &m.metallic_map, &m.normal, &m.emissive, &m.height, &m.snow,
                                    &m.mask}) {
                if (*map && !made_map(**map)) {
                    if (const auto path = map_path(**map)) asset.material_files.push_back(*path);
                }
            }
            // For the RTS path the base colour's alone (all_material_maps):
            // the draws get none of the rest, as when one fails.
            if (!all_maps && kind != MaterialMapKind::base_color) {
                asset.all_material_maps = false;
                map_index[key] = -1;
                return -1;
            }
            std::shared_ptr<const formats::AceDecodeResult> image;
            const auto cache_key = "\x01" + key;
            if (cache) {
                if (const auto it = cache->find(cache_key); it != cache->end()) image = it->second;
            }
            if (!image) image = held_map(cache_key);
            if (!image) {
                std::string note;
                image = build_map(vfs, kind, m, note);
                if (!note.empty()) messages.push_back(note);
                image = hold_map(cache_key, std::move(image));
            }
            if (cache) cache->emplace(cache_key, image);
            if (!image->ok()) {
                messages.push_back(image->error);
                map_index[key] = -1;
                return -1;
            }
            const auto index = static_cast<std::int32_t>(asset.material_maps.size());
            asset.material_maps.push_back({.kind = kind, .key = key, .image = image});
            map_index[key] = index;
            return index;
        };
        for (std::size_t p = 0; p < model.materials.size(); ++p) {
            auto& out = asset.materials[p];
            const auto& signature = signatures[p];
            if (p < own.size() && !own[p].empty()) out.layers.emplace_back(formats::MaterialLayer::model, own[p]);
            if (const auto* drawn = model.materials[p].drawn_texture()) {
                const auto image = drawn->image;
                if (image < by_image.size()) out.layers.insert(out.layers.end(), by_image[image].begin(), by_image[image].end());
            }
            for (const auto e : entries_of[p])
                out.layers.emplace_back(held ? formats::MaterialLayer::inspector : formats::MaterialLayer::shape, shape_file.primitives[e].patch);
            std::vector<formats::MaterialPatch> patches;
            patches.reserve(out.layers.size());
            for (const auto& [_, patch] : out.layers) patches.push_back(patch);
            out.material = formats::resolve_material(rts_material(signature.light_material), patches);
            if (out.layers.empty()) continue;
            const auto& m = out.material;
            if (m.base_color) out.base_color = add_map(MaterialMapKind::base_color, m);
            if (m.packed_maps()) out.orm = add_map(MaterialMapKind::orm, m);
            if (m.normal) out.normal = add_map(MaterialMapKind::normal, m);
            if (m.emissive) out.emissive = add_map(MaterialMapKind::emissive, m);
            if (m.height) out.height = add_map(MaterialMapKind::height, m);
            if (m.snow) out.snow = add_map(MaterialMapKind::snow, m);
            if (m.mask && !m.layers.empty()) out.mask = add_map(MaterialMapKind::mask, m);
        }

        // Tangents for the primitives with a normal map.
        std::vector<bool> normal_mapped(model.materials.size(), false), normal_second(model.materials.size(), false);
        for (std::size_t p = 0; p < asset.materials.size(); ++p) {
            normal_mapped[p] = asset.materials[p].normal >= 0;
            normal_second[p] = asset.materials[p].material.normal && asset.materials[p].material.normal->uv == 1;
        }
        if (std::find(normal_mapped.begin(), normal_mapped.end(), true) != normal_mapped.end()) {
            auto made = make_material_tangents(model, normal_mapped, normal_second);
            if (made.failed) {
                messages.push_back(ui::trf("%s: the tangents could not be made; its normal maps are left off", asset.source_path.str().c_str()));
            } else {
                model.tangents = std::move(made.tangents);
            }
            if (made.degenerate > 0) {
                messages.push_back(ui::trf("%s: %zu triangles with a normal map but no texture area: the map is left off on them",
                                           asset.source_path.str().c_str(), made.degenerate));
            }
        }
    }
    // Every material file looked at, for hot reload; duplicates dropped.
    std::sort(asset.material_files.begin(), asset.material_files.end(), [](const auto& a, const auto& b) { return a.key() < b.key(); });
    asset.material_files.erase(std::unique(asset.material_files.begin(), asset.material_files.end(),
                                           [](const auto& a, const auto& b) { return a.key() == b.key(); }),
                               asset.material_files.end());
    asset.material_messages = messages;
    tell(messages);
}

TerrainMaterialAsset load_terrain_material(const core::Vfs& vfs, const core::VirtualPath& texture) {
    TerrainMaterialAsset out;
    std::vector<std::string> messages;
    const auto name = formats::texture_material_name(texture.filename());
    // The texture's own folder, and TERRTEX when it is a season's folder in it.
    std::vector<core::VirtualPath> files = named_materials(vfs, name, std::string());
    const auto folder = texture.parent();
    if (core::fold_case(folder.filename()) != "terrtex" && core::fold_case(folder.parent().filename()) == "terrtex")
        if (auto file = folder.parent().resolve(name)) files.push_back(*file);
    if (auto file = folder.resolve(name)) files.push_back(*file);
    std::vector<formats::MaterialPatch> patches;
    for (const auto& file : files) {
        if (auto patch = read_texture_material(vfs, file, messages)) patches.push_back(std::move(*patch));
    }
    formats::Material ground;
    ground.roughness = terrain_surface_material.roughness;
    ground.metallic = terrain_surface_material.metallic;
    ground.reflectance = terrain_surface_material.reflectance;
    ground.specular = terrain_surface_material.specular;
    out.material = formats::resolve_material(ground, patches);
    out.found = !patches.empty();
    // The ground's own is Lambert alone (specular 0); a file that does not
    // say otherwise wants its surface to reflect as its numbers make it.
    if (out.found && std::none_of(patches.begin(), patches.end(), [](const auto& p) { return p.specular.has_value(); }))
        out.material.specular = 1.0f;
    if (out.found) {
        const auto& m = out.material;
        const auto map = [&](const MaterialMapKind kind) -> std::shared_ptr<const formats::AceDecodeResult> {
            std::string note;
            auto image = build_map(vfs, kind, m, note);
            if (!note.empty()) messages.push_back(note);
            if (!image->ok()) {
                messages.push_back(image->error);
                return nullptr;
            }
            return image;
        };
        if (m.normal) out.normal = map(MaterialMapKind::normal);
        if (m.packed_maps()) out.orm = map(MaterialMapKind::orm);
    }
    tell(messages);
    return out;
}

} // namespace openrts::renderer
