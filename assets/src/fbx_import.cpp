// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// FBX (assets/model_import.hpp), read by ufbx (third_party/ufbx, MIT).

#include <openrts/assets/model_import.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>

#include <ufbx.h>

#include "affine.hpp"
#include "model_builder.hpp"

namespace openrts::assets {

namespace {

constexpr double frames_per_second = 30.0;

using detail::Affine;

Affine affine(const ufbx_matrix& from) {
    Affine out;
    for (std::size_t c = 0; c < 4; ++c)
        for (std::size_t r = 0; r < 3; ++r) out.m[r][c] = from.cols[c].v[r];
    return out;
}

std::array<double, 3> operator*(const Affine& a, const ufbx_vec3& p) { return a * std::array<double, 3>{p.x, p.y, p.z}; }

// A name of the file: the older programs wrote them in the system's letters.
std::string text(const ufbx_string& from) {
    return from.length ? detail::as_utf8({from.data, from.length}) : std::string{};
}

// The file's animations in the order they are taken: a node's first is the
// one played (detail::complete_model). Blender writes every action for every
// object ("door|doorAction", "door|wheelAction"): of an object with actions
// named after it only those, the closest name first.
std::vector<const ufbx_anim_stack*> stacks_in_order(const ufbx_scene& scene) {
    const auto parts = [](const ufbx_anim_stack& stack) {
        const auto name = detail::lower_ascii(text(stack.name));
        const auto bar = name.find('|');
        return bar == std::string::npos ? std::pair{std::string(), name} : std::pair{name.substr(0, bar), name.substr(bar + 1)};
    };
    std::map<std::string, std::size_t> closest; // by the object: its own action's length
    for (const auto* stack : scene.anim_stacks) {
        const auto [object, action] = parts(*stack);
        if (object.empty() || !action.starts_with(object)) continue;
        const auto it = closest.emplace(object, action.size()).first;
        it->second = (std::min)(it->second, action.size());
    }
    std::vector<const ufbx_anim_stack*> first, further;
    for (const auto* stack : scene.anim_stacks) {
        const auto [object, action] = parts(*stack);
        const auto own = closest.find(object);
        if (own == closest.end()) first.push_back(stack);
        else if (action.starts_with(object)) (action.size() == own->second ? first : further).push_back(stack);
    }
    first.insert(first.end(), further.begin(), further.end());
    return first;
}

std::string text(const ufbx_blob& from) {
    return from.size ? std::string(static_cast<const char*>(from.data), from.size) : std::string{};
}

// A direction of the file as a row: which axis, which way.
void set_row(double (&row)[4], const ufbx_coordinate_axis axis, const double times) {
    const auto which = static_cast<int>(axis);
    row[0] = row[1] = row[2] = row[3] = 0.0;
    row[which / 2] = which % 2 ? -times : times;
}

// The shapes games collide with, made for Unreal: not to be seen.
bool collision_shape(const std::string_view name) {
    for (const std::string_view prefix : {"UCX_", "UBX_", "USP_", "UCP_"})
        if (name.starts_with(prefix)) return true;
    return false;
}

ImportText reason(const ufbx_error_type error) {
    switch (error) {
    case UFBX_ERROR_UNRECOGNIZED_FILE_FORMAT:
    case UFBX_ERROR_FEATURE_DISABLED: return ImportText::not_fbx;
    case UFBX_ERROR_EMPTY_FILE:
    case UFBX_ERROR_TRUNCATED_FILE: return ImportText::cut_short;
    case UFBX_ERROR_UNSUPPORTED_VERSION: return ImportText::old_fbx;
    case UFBX_ERROR_OUT_OF_MEMORY:
    case UFBX_ERROR_MEMORY_LIMIT:
    case UFBX_ERROR_ALLOCATION_LIMIT: return ImportText::too_big;
    default: return ImportText::damaged;
    }
}

constexpr std::size_t most_memory = std::size_t{2} << 30;

ufbx_load_opts load_options() {
    ufbx_load_opts load{};
    load.temp_allocator.memory_limit = most_memory;
    load.result_allocator.memory_limit = most_memory;
    load.no_format_from_extension = true;
    load.allow_unsafe = true; // for the next line only: the names as they are, made UTF-8 by text()
    load.unicode_error_handling = UFBX_UNICODE_ERROR_HANDLING_UNSAFE_IGNORE;
    return load;
}

float grey(const ufbx_vec3& c) { return detail::real((c.x + c.y + c.z) / 3.0); }

} // namespace

std::optional<std::vector<NamedFile>> files_named_in_fbx(const std::string_view bytes, ImportMessage& why) {
    auto load = load_options();
    load.ignore_geometry = true;
    load.ignore_animation = true;
    ufbx_error error;
    const std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)> scene(ufbx_load_memory(bytes.data(), bytes.size(), &load, &error), &ufbx_free_scene);
    if (!scene || scene->metadata.file_format != UFBX_FILE_FORMAT_FBX) {
        why = {.text = scene ? ImportText::not_fbx : reason(error.type)};
        return std::nullopt;
    }
    std::vector<NamedFile> out;
    std::set<std::string> seen;
    for (const auto* texture : scene->textures) {
        if (texture->type != UFBX_TEXTURE_FILE || texture->content.size) continue;
        // The importer goes by these in turn: they differ in the folders.
        for (const auto& written : {text(texture->raw_relative_filename), text(texture->raw_filename), text(texture->raw_absolute_filename)}) {
            if (written.empty()) continue;
            auto name = detail::as_utf8(written);
            if (seen.insert(name).second) out.push_back({.name = std::move(name), .what = "images[" + std::to_string(out.size()) + "]"});
            break;
        }
    }
    return out;
}

ModelImport import_fbx(const std::string_view bytes, const std::string_view name, const ModelFileReader& read, const ModelImportOptions& options) {
    ModelImport out;
    Model& m = out.model;
    m.origin.importer = importer_name(ModelFile::fbx);
    m.origin.importer_version = fbx_importer_version;

    auto load = load_options();
    load.evaluate_skinning = true;
    load.clean_skin_weights = true;
    load.use_blender_pbr_material = true;
    load.generate_missing_normals = true;
    load.normalize_normals = true;
    load.node_depth_limit = 200;
    load.inherit_mode_handling = UFBX_INHERIT_MODE_HANDLING_COMPENSATE;
    load.pivot_handling = UFBX_PIVOT_HANDLING_ADJUST_TO_PIVOT;
    ufbx_error error;
    const std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)> scene(ufbx_load_memory(bytes.data(), bytes.size(), &load, &error), &ufbx_free_scene);
    if (!scene) {
        detail::fail(out, reason(error.type));
        return out;
    }
    if (scene->metadata.file_format != UFBX_FILE_FORMAT_FBX) {
        detail::fail(out, ImportText::not_fbx);
        return out;
    }
    for (const auto& warning : scene->metadata.warnings)
        if (warning.type == UFBX_WARNING_TRUNCATED_ARRAY || warning.type == UFBX_WARNING_INDEX_CLAMPED || warning.type == UFBX_WARNING_MISSING_GEOMETRY_DATA)
            say(out.warnings, ImportText::breaks_rules);

    // What is drawn: a mesh with faces on a node that is seen.
    const auto count = scene->nodes.count;
    std::vector<char> hidden(count, 0), drawn(count, 0), kept(count, 0);
    std::vector<int> level(count, 0);
    std::vector<float> group_distances;
    std::size_t triangles = 0, curves = 0;
    for (std::size_t i = 0; i < count; ++i) { // the parents come first
        const auto& node = *scene->nodes[i];
        const auto* parent = node.parent;
        const auto node_name = text(node.name);
        const bool inherits = ufbx_find_real(&node.props, "Visibility Inheritance", 1.0) != 0.0;
        hidden[i] = !node.visible || (parent && inherits && hidden[parent->typed_id]);
        if (const auto own = detail::level_of_name(node_name)) level[i] = *own;
        else if (parent) level[i] = level[parent->typed_id];
        if (parent && parent->attrib_type == UFBX_ELEMENT_LOD_GROUP && !detail::level_of_name(node_name)) {
            const auto& group = *ufbx_as_lod_group(parent->attrib);
            for (std::size_t child = 0; child < parent->children.count; ++child)
                if (parent->children[child] == &node) level[i] = static_cast<int>((std::min)(child, std::size_t{15}));
            if (!group.relative_distances && group.lod_levels.count > group_distances.size() + 1) {
                // Shown from its distance on: the level before it up to there.
                group_distances.clear();
                for (std::size_t l = 1; l < group.lod_levels.count && l < 16; ++l) group_distances.push_back(static_cast<float>(group.lod_levels[l].distance));
            }
        }
        if (hidden[i]) continue;
        if (node.attrib_type == UFBX_ELEMENT_NURBS_SURFACE || node.attrib_type == UFBX_ELEMENT_NURBS_CURVE || node.attrib_type == UFBX_ELEMENT_LINE_CURVE) ++curves;
        if (!node.mesh || collision_shape(node_name) || node.mesh->num_triangles == 0) continue;
        drawn[i] = 1;
        triangles += node.mesh->num_triangles;
        if (node.mesh->skin_deformers.count) say(out.warnings, ImportText::skeleton_left_out);
        if (node.mesh->blend_deformers.count) say(out.warnings, ImportText::shape_keys_left_out);
    }
    if (curves) say(out.warnings, ImportText::curves_left_out);
    if (triangles == 0) {
        detail::fail(out, ImportText::no_faces);
        return out;
    }
    if (triangles > detail::most_triangles) {
        detail::fail(out, ImportText::too_detailed, {std::to_string(triangles), std::to_string(detail::most_triangles)});
        return out;
    }
    // Their nodes, those above them, and the empty ones (named places).
    for (std::size_t i = count; i-- > 0;) {
        const auto& node = *scene->nodes[i];
        if (node.is_root) continue;
        if (drawn[i] || (!hidden[i] && (!node.attrib || node.attrib_type == UFBX_ELEMENT_EMPTY))) kept[i] = 1;
        if (kept[i] && node.parent) kept[node.parent->typed_id] = 1;
    }

    // The file's axes to MSTS's: x to the right, y up, z away from the front.
    ufbx_coordinate_axes axes = scene->settings.axes;
    if (options.up != UpAxis::automatic || !ufbx_coordinate_axes_valid(axes)) {
        const bool z_up = options.up == UpAxis::z;
        axes = {UFBX_COORDINATE_AXIS_POSITIVE_X, z_up ? UFBX_COORDINATE_AXIS_POSITIVE_Z : UFBX_COORDINATE_AXIS_POSITIVE_Y,
                z_up ? UFBX_COORDINATE_AXIS_NEGATIVE_Y : UFBX_COORDINATE_AXIS_POSITIVE_Z};
    }
    out.up = axes.up == UFBX_COORDINATE_AXIS_POSITIVE_Z || axes.up == UFBX_COORDINATE_AXIS_NEGATIVE_Z ? UpAxis::z : UpAxis::y;
    Affine turn;
    set_row(turn.m[0], axes.right, 1.0);
    set_row(turn.m[1], axes.up, 1.0);
    set_row(turn.m[2], axes.front, options.mirror_z ? -1.0 : 1.0);

    // The place of a mesh's vertex on its node, in the file's world.
    const auto placed = [](const ufbx_node& node) {
        return node.mesh->skinned_is_local ? affine(node.geometry_to_world) : Affine{};
    };
    if (options.unit > 0.0f) {
        out.unit = options.unit;
    } else {
        // What the file says, unless that makes it a speck or a mountain.
        std::array<double, 3> low{1e300, 1e300, 1e300}, high{-1e300, -1e300, -1e300};
        for (std::size_t i = 0; i < count; ++i) {
            if (!drawn[i]) continue;
            const auto& node = *scene->nodes[i];
            const auto place = placed(node);
            for (const auto& at : node.mesh->skinned_position.values) {
                const auto p = place * at;
                if (!(std::abs(p[0]) < 1e12 && std::abs(p[1]) < 1e12 && std::abs(p[2]) < 1e12)) continue; // nowhere
                for (std::size_t c = 0; c < 3; ++c) {
                    low[c] = (std::min)(low[c], p[c]);
                    high[c] = (std::max)(high[c], p[c]);
                }
            }
        }
        const double largest = (std::max)({high[0] - low[0], high[1] - low[1], high[2] - low[2]});
        const double said = scene->settings.unit_meters;
        out.unit = static_cast<float>(said);
        if (!(said > 0.0) || !std::isfinite(said) || largest * said < 0.01 || largest * said > 5000.0) {
            const auto guessed = detail::guess_unit(largest);
            out.unit = guessed.metres;
            out.unit_guessed = true;
            say(out.warnings, guessed.said);
        }
    }
    const double scale = static_cast<double>(out.unit) * options.scale;
    for (auto& row : turn.m)
        for (auto& x : row) x *= scale;
    for (auto& distance : group_distances) distance *= static_cast<float>(scale);

    // The nodes: each at its place, along the model's axes, its own turn and
    // size put into its vertices. So a wheel turns about the axle whatever
    // the program's axes were, as an MSTS shape's does.
    detail::ImageFinder images(out, name, read, options);
    detail::ModelBuilder builder(out, images, options);
    std::vector<std::int32_t> index(count, -1);
    std::vector<std::array<double, 3>> place(count, std::array{0.0, 0.0, 0.0}); // in the model
    std::vector<Affine> into(count); // from the node's own space to its new one
    for (std::size_t i = 0; i < count; ++i) {
        const auto& node = *scene->nodes[i];
        into[i] = turn * affine(node.node_to_world);
        if (!node.is_root) {
            for (std::size_t c = 0; c < 3; ++c) {
                auto& at = into[i].m[c][3];
                if (!(std::abs(at) < 1e12)) at = 0.0; // no place at all
                place[i][c] = at;
                at = 0.0;
            }
        }
        if (!kept[i] || node.is_root) continue;
        std::int32_t parent = -1;
        std::array<double, 3> above{0.0, 0.0, 0.0};
        if (node.parent && index[node.parent->typed_id] >= 0) {
            parent = index[node.parent->typed_id];
            above = place[node.parent->typed_id];
        }
        const std::array<float, 3> offset{static_cast<float>(place[i][0] - above[0]), static_cast<float>(place[i][1] - above[1]),
                                          static_cast<float>(place[i][2] - above[2])};
        auto node_name = text(node.name);
        if (node_name.empty()) node_name = "node" + std::to_string(i);
        index[i] = builder.add_node(std::move(node_name), parent, offset);
    }

    // The materials.
    std::map<const void*, std::string> carried;
    const auto image_of = [&](const ufbx_material_map& map, const std::string& material) -> std::string {
        if (!map.texture || !map.texture_enabled) return {};
        const auto& files = map.texture->file_textures;
        if (files.count == 0) return {};
        if (files.count > 1) say(out.warnings, ImportText::texture_layers, {material});
        const auto& file = *files[0];
        const void* key = file.content.size ? file.content.data : &file;
        if (const auto it = carried.find(key); it != carried.end()) return it->second;
        const std::array<std::string, 3> names{text(file.raw_relative_filename), text(file.raw_filename), text(file.raw_absolute_filename)};
        std::string image;
        if (file.content.size) {
            const auto shown = std::find_if(names.begin(), names.end(), [](const std::string& n) { return !n.empty(); });
            const std::string_view file_name = shown == names.end() ? std::string_view{} : detail::file_part(*shown);
            const auto dot = file_name.rfind('.');
            image = images.carry(text(file.content), dot == std::string_view::npos ? std::string_view{} : file_name.substr(dot), file_name);
        }
        if (image.empty()) image = images.find(names);
        carried.emplace(key, image);
        return image;
    };
    struct Used {
        std::size_t material = 0;
        std::string uv, uv2;  // its maps' uv sets by name; empty: not said
        Affine placed;        // the maps' place on the surface
        bool moved = false;
    };
    std::map<const ufbx_material*, Used> used;
    const auto material_of = [&](const ufbx_material* source) -> const Used& {
        if (const auto it = used.find(source); it != used.end()) return it->second;
        Used result;
        detail::SourceMaterial made;
        if (!source) {
            made.name = "default";
        } else {
            const auto& pbr = source->pbr;
            const auto& fbx = source->fbx;
            const bool physical = source->features.pbr.enabled;
            made.name = text(source->name);
            const auto colour = [](const ufbx_material_map& map, const ufbx_material_map& factor) {
                const double times = factor.has_value ? factor.value_real : 1.0;
                return std::array{detail::real(map.value_vec3.x * times), detail::real(map.value_vec3.y * times), detail::real(map.value_vec3.z * times)};
            };
            const auto picture = [&](const ufbx_material_map& map) { return image_of(map, made.name); };
            if (pbr.base_color.has_value) made.colour = colour(pbr.base_color, pbr.base_factor);
            made.image = picture(pbr.base_color);
            // Black under a texture that is not here: a zero, not its colour.
            if (made.image.empty() && pbr.base_color.texture && made.colour[0] + made.colour[1] + made.colour[2] < 0.01f) made.colour = {0.8f, 0.8f, 0.8f};
            // How much is seen: a material of the old kind has a word of its
            // own for it, else its transparency's colour times its factor.
            const auto* opacity = &pbr.opacity;
            if (pbr.opacity.has_value) made.opacity = grey(pbr.opacity.value_vec3);
            else if (!physical) {
                if (const auto* own = ufbx_find_prop(&source->props, "Opacity")) made.opacity = detail::real(own->value_real);
                else if (fbx.transparency_factor.has_value && fbx.transparency_color.has_value)
                    made.opacity = 1.0f - detail::real(fbx.transparency_factor.value_real) * grey(fbx.transparency_color.value_vec3);
            }
            if (!opacity->texture) opacity = fbx.transparency_color.texture ? &fbx.transparency_color : &fbx.transparency_factor;
            made.opacity_image = picture(*opacity);
            const bool blender = source->shader_type == UFBX_SHADER_BLENDER_PHONG;
            if (physical || blender) {
                if (pbr.roughness.has_value || pbr.glossiness.has_value) made.roughness = detail::real(pbr.roughness.value_real);
                if (pbr.metalness.has_value) made.metallic = detail::real(pbr.metalness.value_real);
                made.roughness_image = picture(pbr.roughness);
                made.metallic_image = picture(pbr.metalness);
                made.occlusion_image = picture(pbr.ambient_occlusion);
                if (!made.roughness_image.empty() && !(made.roughness > 0.0f)) made.roughness = 1.0f;
                if (!made.metallic_image.empty() && !(made.metallic > 0.0f)) made.metallic = 1.0f;
            } else if (pbr.roughness.has_value && fbx.specular_color.has_value
                       && grey(fbx.specular_color.value_vec3) * (fbx.specular_factor.has_value ? fbx.specular_factor.value_real : 1.0) > 0.01) {
                made.roughness = detail::real(pbr.roughness.value_real); // from its shine
            }
            const auto* normal = pbr.normal_map.texture ? &pbr.normal_map : &fbx.normal_map;
            if (normal->texture) {
                made.normal_image = picture(*normal);
            } else if (fbx.bump.texture) {
                // Many programs keep a normal map where the relief goes.
                const auto image = picture(fbx.bump);
                if (!image.empty() && images.look(image).normal_map) {
                    made.normal_image = image;
                    normal = &fbx.bump;
                } else if (!image.empty()) {
                    say(out.warnings, ImportText::bump_left_out, {image});
                }
            }
            made.emission_image = picture(pbr.emission_color);
            if (pbr.emission_color.has_value) made.emission = colour(pbr.emission_color, pbr.emission_factor);
            if (!made.emission_image.empty() && made.emission[0] + made.emission[1] + made.emission[2] <= 0.0f && !pbr.emission_factor.has_value)
                made.emission = {1.0f, 1.0f, 1.0f};
            made.two_sided = source->features.double_sided.enabled && source->features.double_sided.is_explicit;
            made.unlit = source->features.unlit.enabled;

            // The first map says where all of them lie; a map on another uv
            // set is drawn on the second.
            const ufbx_texture* first = nullptr;
            const auto lies = [&](const ufbx_material_map& map, const std::string& image, bool* second) {
                if (image.empty() || !map.texture) return;
                const auto& texture = map.texture->file_textures.count ? *map.texture->file_textures[0] : *map.texture;
                const auto set = text(texture.uv_set);
                if (!first) {
                    first = &texture;
                    result.uv = set;
                    if (texture.has_uv_transform) {
                        result.placed = affine(texture.uv_to_texture);
                        result.moved = true;
                    }
                    return;
                }
                if (second && !set.empty() && !result.uv.empty() && set != result.uv && (result.uv2.empty() || result.uv2 == set)) {
                    result.uv2 = set;
                    *second = true;
                }
                const auto here = texture.has_uv_transform ? affine(texture.uv_to_texture) : Affine{};
                for (std::size_t r = 0; r < 2; ++r)
                    for (std::size_t c = 0; c < 4; ++c)
                        if (std::abs(here.m[r][c] - result.placed.m[r][c]) > 1e-4) {
                            say(out.warnings, ImportText::texture_uv_transform, {made.name});
                            return;
                        }
            };
            lies(pbr.base_color, made.image, nullptr);
            lies(*normal, made.normal_image, &made.normal_uv2);
            lies(pbr.roughness, made.roughness_image, &made.roughness_uv2);
            lies(pbr.metalness, made.metallic_image, &made.metallic_uv2);
            lies(pbr.ambient_occlusion, made.occlusion_image, &made.occlusion_uv2);
            lies(pbr.emission_color, made.emission_image, &made.emission_uv2);
        }
        result.material = builder.add_material(std::move(made));
        return used.emplace(source, std::move(result)).first->second;
    };

    // The faces.
    std::vector<std::uint32_t> cut;
    std::size_t broken = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (!drawn[i]) continue;
        const auto& node = *scene->nodes[i];
        const auto& mesh = *node.mesh;
        auto to_node = turn * placed(node);
        const bool flip = determinant(to_node) < 0.0;
        // The normals' own: the inverse's transpose, whatever its length.
        const auto to_normal = cofactors(to_node);
        for (std::size_t c = 0; c < 3; ++c) to_node.m[c][3] -= place[i][c];
        cut.resize(mesh.max_face_triangles * 3);
        if (mesh.num_line_faces || mesh.num_point_faces) say(out.warnings, ImportText::lines_left_out);
        const auto set_named = [&](const std::string& wanted) -> const ufbx_uv_set* {
            for (const auto& set : mesh.uv_sets)
                if (!wanted.empty() && text(set.name) == wanted) return &set;
            return nullptr;
        };
        for (std::size_t f = 0; f < mesh.faces.count; ++f) {
            const auto face = mesh.faces[f];
            if (face.num_indices < 3 || (f < mesh.face_hole.count && mesh.face_hole[f])) continue;
            const auto slot = f < mesh.face_material.count ? mesh.face_material[f] : 0u;
            const ufbx_material* source = slot < node.materials.count ? node.materials[slot] : slot < mesh.materials.count ? mesh.materials[slot] : nullptr;
            const auto& material = material_of(source);
            const auto part = builder.part(index[i], material.material, static_cast<std::uint8_t>(level[i]));
            const auto* uv = set_named(material.uv);
            if (!uv && mesh.uv_sets.count) uv = &mesh.uv_sets[0];
            const auto* uv2 = set_named(material.uv2);
            if (!uv2 && material.uv2.empty())
                for (const auto& set : mesh.uv_sets)
                    if (!uv2 && &set != uv) uv2 = &set;
            if (uv2) m.second_uv = true;
            bool good = true;
            const auto vertex = [&](const std::uint32_t corner) {
                Vertex v;
                const auto at = to_node * ufbx_get_vertex_vec3(&mesh.skinned_position, corner);
                for (std::size_t c = 0; c < 3; ++c) {
                    good = good && std::abs(at[c]) < 1e7;
                    v.position[c] = detail::real(at[c]);
                }
                std::array<double, 3> n{0.0, 1.0, 0.0};
                if (mesh.skinned_normal.exists) {
                    n = to_normal * ufbx_get_vertex_vec3(&mesh.skinned_normal, corner);
                    const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) * (flip ? -1.0 : 1.0);
                    if (std::abs(length) > 0.0 && std::isfinite(length))
                        for (auto& x : n) x /= length;
                    else n = {0.0, 1.0, 0.0};
                }
                for (std::size_t c = 0; c < 3; ++c) v.normal[c] = static_cast<float>(n[c]);
                const auto on = [&](const ufbx_uv_set* set, float (&into_uv)[2]) {
                    if (!set || !set->vertex_uv.exists) return false;
                    const auto t = ufbx_get_vertex_vec2(&set->vertex_uv, corner);
                    std::array<double, 2> p{t.x, t.y};
                    if (material.moved)
                        p = {material.placed.m[0][0] * t.x + material.placed.m[0][1] * t.y + material.placed.m[0][3],
                             material.placed.m[1][0] * t.x + material.placed.m[1][1] * t.y + material.placed.m[1][3]};
                    into_uv[0] = detail::on_image(p[0]);
                    into_uv[1] = detail::on_image(1.0 - p[1]);
                    return true;
                };
                on(uv, v.uv);
                if (!on(uv2, v.uv2)) std::copy(std::begin(v.uv), std::end(v.uv), v.uv2);
                if (mesh.vertex_color.exists) {
                    const auto c = ufbx_get_vertex_vec4(&mesh.vertex_color, corner);
                    const auto part_of = [](const ufbx_real x) { return x > 0.0 ? static_cast<float>((std::min)(x, ufbx_real{1.0})) : 0.0f; };
                    v.colour1 = detail::pack_colour({part_of(c.x), part_of(c.y), part_of(c.z), part_of(c.w)});
                } else {
                    v.colour1 = 0xFFFFFFFFu;
                }
                return v;
            };
            const auto made = ufbx_triangulate_face(cut.data(), cut.size(), &mesh, face);
            for (std::uint32_t t = 0; t < made; ++t) {
                good = true;
                const auto a = vertex(cut[t * 3]), b = vertex(cut[t * 3 + 1]), c = vertex(cut[t * 3 + 2]);
                if (good) builder.triangle(part, a, flip ? c : b, flip ? b : c);
                else ++broken;
            }
        }
    }
    if (broken) say(out.warnings, ImportText::broken_faces, {std::to_string(broken)});
    if (!builder.finish(group_distances)) {
        detail::fail(out, broken ? ImportText::damaged : ImportText::no_faces);
        return out;
    }

    // The animations: each stack that moves a node of the model, at 30
    // frames a second. A node's new place is its parent's old space, its own
    // movement and its rest undone: into[parent] · L(t) · into[node]⁻¹.
    const auto close = [&](const double a, const double b) { return std::abs(a - b) <= 1e-4; };
    std::size_t keys = 0;
    for (const auto* stack : stacks_in_order(*scene)) {
        ufbx_bake_opts bake{};
        bake.temp_allocator.memory_limit = most_memory;
        bake.result_allocator.memory_limit = most_memory;
        bake.trim_start_time = true;
        bake.key_reduction_enabled = true;
        bake.key_reduction_rotation = true;
        const std::unique_ptr<ufbx_baked_anim, decltype(&ufbx_free_baked_anim)> baked(ufbx_bake_anim(scene.get(), stack->anim, &bake, nullptr), &ufbx_free_baked_anim);
        if (!baked) continue;
        Animation animation;
        animation.frame_rate = static_cast<std::uint32_t>(frames_per_second);
        std::uint32_t last = 0;
        for (const auto& moved : baked->nodes) {
            if (moved.typed_id >= count || index[moved.typed_id] < 0) continue;
            const auto& node = *scene->nodes[moved.typed_id];
            const auto rest = inverse(into[moved.typed_id]);
            if (!rest || !node.parent) continue;
            const auto& above = into[node.parent->typed_id];
            std::map<std::uint32_t, double> frames; // each with its key's own time
            const auto take = [&](const auto& list) {
                for (const auto& key : list)
                    if (key.time >= 0.0 && key.time < 86400.0 && frames.size() < 1'000'000) {
                        auto& time = frames[static_cast<std::uint32_t>(std::lround(key.time * frames_per_second))];
                        time = (std::max)(time, key.time);
                    }
            };
            take(moved.translation_keys);
            take(moved.rotation_keys);
            take(moved.scale_keys);
            formats::ShapeAnimationNode made{.name = m.nodes[static_cast<std::size_t>(index[moved.typed_id])].name, .matrix_index = index[moved.typed_id]};
            const auto& still = m.nodes[static_cast<std::size_t>(index[moved.typed_id])].values;
            bool moves = false, turns = false, scaled = false;
            for (const auto& [frame, time] : frames) {
                ufbx_transform local = node.local_transform;
                if (moved.translation_keys.count) local.translation = ufbx_evaluate_baked_vec3(moved.translation_keys, time);
                if (moved.rotation_keys.count) local.rotation = ufbx_evaluate_baked_quat(moved.rotation_keys, time);
                if (moved.scale_keys.count) local.scale = ufbx_evaluate_baked_vec3(moved.scale_keys, time);
                const auto now = above * affine(ufbx_transform_to_matrix(&local)) * *rest;
                const auto q = turn_of(now, scaled);
                const std::array<double, 3> at{now.m[0][3], now.m[1][3], now.m[2][3]};
                if (!q || !now.finite()) continue;
                for (std::size_t c = 0; c < 3; ++c) moves = moves || !close(at[c], still[9 + c]);
                turns = turns || !close((*q)[0], 0.0) || !close((*q)[1], 0.0) || !close((*q)[2], 0.0);
                made.positions.push_back({.frame = frame, .value = {static_cast<float>(at[0]), static_cast<float>(at[1]), static_cast<float>(at[2])}});
                // MSTS keeps a turn's conjugate (formats::set_rotation).
                made.rotations.push_back({.frame = frame, .value = {static_cast<float>(-(*q)[0]), static_cast<float>(-(*q)[1]), static_cast<float>(-(*q)[2]),
                                                                    static_cast<float>((*q)[3])}});
            }
            if (scaled) say(out.warnings, ImportText::scale_keys_left_out);
            if (!moves) made.positions.clear();
            if (!turns) made.rotations.clear();
            if (!moves && !turns) continue;
            last = (std::max)(last, frames.rbegin()->first);
            keys += made.positions.size() + made.rotations.size();
            animation.nodes.push_back(std::move(made));
            if (keys > 5'000'000) break;
        }
        if (animation.nodes.empty() || last == 0) continue;
        animation.frame_count = last + 1;
        m.animations.push_back(std::move(animation));
        if (keys > 5'000'000) break;
    }
    detail::complete_model(out, options);
    return out;
}

} // namespace openrts::assets
