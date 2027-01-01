// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-train-check <root> --cab <TRAINSET folder> <eng>
//
// The 3-D cab of an engine: its cab shape (EngExtended Cabin, through a
// .repaint when there is one) and .sd, and how the .sd's switches and
// displays find their nodes in the shape (RTS binds them by name). Prints
// what is bound and what is not, and the shape's animation frames.

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/tail_disc.hpp>
#include <openrts/audio/interior_acoustics.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/cab_description.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/formats/shape_binary.hpp>
#include <openrts/formats/shape_file.hpp>

namespace openrts {

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

using Point = std::array<float, 3>;
using Triangle = std::array<Point, 3>;

// The shape through the model loader (the hybrid .gltf/.bin or the legacy
// .s), in the ShapeModel shape the diagnostics below read.
formats::ShapeModel load_shape_model(const core::Vfs& vfs, const core::VirtualPath& path) {
    const auto loaded = assets::load_msts_shape(vfs, path);
    const auto& model = loaded.model;
    formats::ShapeModel out;
    if (!model.ok()) {
        out.error = model.error;
        return out;
    }
    out.vertices = model.vertices;
    out.indices = model.indices;
    out.matrices = model.nodes;
    out.hierarchy = model.parents;
    out.animations = model.animations;
    out.level_distances = model.level_distances;
    out.second_uv = model.second_uv;
    for (const auto& image : model.images) out.images.push_back(core::utf8_path(image));
    const auto intern = [](std::vector<std::string>& list, const std::string& text) {
        for (std::size_t i = 0; i < list.size(); ++i)
            if (list[i] == text) return static_cast<std::uint32_t>(i);
        list.push_back(text);
        return static_cast<std::uint32_t>(list.size() - 1);
    };
    for (const auto& material : model.materials) {
        formats::ShapePrimitiveState state;
        state.flags = material.flags;
        state.name = material.name;
        state.z_bias = material.z_bias;
        state.alpha_test_mode = material.alpha_test;
        state.z_buffer_mode = material.z_buffer;
        state.texture_count = material.texture_count;
        state.texture_index = static_cast<std::uint32_t>(out.textures.size());
        for (const auto& slot : material.textures) {
            formats::ShapeTextureState texture;
            texture.image_index = slot.image;
            texture.filter_mode_index = intern(out.filter_names, slot.filter);
            texture.mipmap_lod_bias = slot.mip_bias;
            out.textures.push_back(std::move(texture));
        }
        state.shader_index = intern(out.shader_names, material.shader);
        if (material.vertex_state) {
            formats::ShapeVertexState vertex;
            vertex.flags = material.vertex_flags;
            vertex.matrix_index = material.node;
            vertex.light_material_index = material.light_material;
            vertex.light_config_index = material.light_config;
            state.vertex_state_index = static_cast<std::int32_t>(out.vertex_states.size());
            out.vertex_states.push_back(vertex);
        }
        out.primitive_states.push_back(std::move(state));
    }
    for (const auto& draw : model.draws) {
        formats::ShapeDrawRange range;
        range.first_index = draw.first_index;
        range.index_count = draw.index_count;
        range.primitive_state_index = draw.material;
        range.matrix_index = draw.node;
        range.level = draw.level;
        out.draws.push_back(range);
    }
    return out;
}

// MSTS row-vector matrix: v' = v * M, rows are the basis images, then the translation.
Point to_parent(const formats::ShapeMatrix& m, const Point& p) {
    const auto& v = m.values;
    return {p[0] * v[0] + p[1] * v[3] + p[2] * v[6] + v[9], p[0] * v[1] + p[1] * v[4] + p[2] * v[7] + v[10],
            p[0] * v[2] + p[1] * v[5] + p[2] * v[8] + v[11]};
}

// The nearest distance level's triangles in shape coordinates.
std::vector<Triangle> triangles(const formats::ShapeModel& model) {
    std::vector<Triangle> out;
    for (const auto& draw : model.draws) {
        if (draw.level != 0) continue;
        for (std::uint32_t i = 0; i + 2 < draw.index_count; i += 3) {
            Triangle t{};
            for (int k = 0; k < 3; ++k) {
                const auto& v = model.vertices[model.indices[draw.first_index + i + k]];
                Point p{v.position[0], v.position[1], v.position[2]};
                std::int32_t node = draw.matrix_index;
                for (std::size_t guard = 0; node >= 0 && static_cast<std::size_t>(node) < model.matrices.size()
                                            && guard <= model.matrices.size();
                     ++guard) {
                    p = to_parent(model.matrices[static_cast<std::size_t>(node)], p);
                    node = model.hierarchy[static_cast<std::size_t>(node)];
                }
                t[static_cast<std::size_t>(k)] = p;
            }
            out.push_back(t);
        }
    }
    return out;
}

// The height of a triangle straight above or below (x, z), if it covers it.
std::optional<float> height_at(const Triangle& t, const float x, const float z) {
    const float x0 = t[0][0], z0 = t[0][2];
    const float d = (t[1][2] - t[2][2]) * (x0 - t[2][0]) + (t[2][0] - t[1][0]) * (z0 - t[2][2]);
    if (std::abs(d) < 1e-9f) return std::nullopt;
    const float a = ((t[1][2] - t[2][2]) * (x - t[2][0]) + (t[2][0] - t[1][0]) * (z - t[2][2])) / d;
    const float b = ((t[2][2] - z0) * (x - t[2][0]) + (x0 - t[2][0]) * (z - t[2][2])) / d;
    const float c = 1.0f - a - b;
    if (a < 0.0f || b < 0.0f || c < 0.0f) return std::nullopt;
    return a * t[0][1] + b * t[1][1] + c * t[2][1];
}

// The shape reports shared by --cab and --shape: --node-bounds A,B,... (each
// named node's first-level draws: bounds in the shape's space, image, shader,
// light material, UV and vertex-alpha ranges) and --image-nodes (the nodes
// each image is drawn on).
void report_shape(const formats::ShapeModel& model, const std::vector<std::string>& args) {
    if (const auto at = std::find(args.begin(), args.end(), "--draw-vertices"); at != args.end() && at + 1 != args.end()) {
        // One draw's triangles in the shape's space: --draw-vertices <draw index>
        // (as --node-bounds numbers them), "x y z" per vertex, three a triangle.
        const auto d = static_cast<std::size_t>(std::atoi((at + 1)->c_str()));
        if (d < model.draws.size()) {
            const auto& draw = model.draws[d];
            for (std::uint32_t k = 0; k < draw.index_count; ++k) {
                const auto index = model.indices[draw.first_index + k];
                if (index >= model.vertices.size()) continue;
                float p[3] = {model.vertices[index].position[0], model.vertices[index].position[1], model.vertices[index].position[2]};
                std::int32_t node = draw.matrix_index;
                for (std::size_t guard = 0; node >= 0 && guard <= model.matrices.size(); ++guard) {
                    const auto& m = model.matrices[node].values;
                    const float q[3] = {p[0] * m[0] + p[1] * m[3] + p[2] * m[6] + m[9], p[0] * m[1] + p[1] * m[4] + p[2] * m[7] + m[10],
                                        p[0] * m[2] + p[1] * m[5] + p[2] * m[8] + m[11]};
                    p[0] = q[0];
                    p[1] = q[1];
                    p[2] = q[2];
                    node = model.hierarchy[node];
                }
                std::printf("v %.5f %.5f %.5f uv %.5f %.5f\n", p[0], p[1], p[2], model.vertices[index].uv[0],
                            model.vertices[index].uv[1]);
            }
        }
    }
    if (const auto at = std::find(args.begin(), args.end(), "--anim-nodes"); at != args.end() && at + 1 != args.end()) {
        // The animation keys of the named nodes: --anim-nodes A,B,...
        const std::string wanted = "," + lower(*(at + 1)) + ",";
        for (std::size_t a = 0; a < model.animations.size(); ++a) {
            for (const auto& node : model.animations[a].nodes) {
                if (wanted.find("," + lower(node.name) + ",") == std::string::npos) continue;
                std::printf("animation %zu (%u frames, %u a second) node %s:\n", a, model.animations[a].frame_count,
                            model.animations[a].frame_rate, node.name.c_str());
                for (const auto& key : node.positions)
                    std::printf("  frame %u position %.5f %.5f %.5f\n", key.frame, key.value[0], key.value[1], key.value[2]);
                for (const auto& key : node.rotations)
                    std::printf("  frame %u rotation %.5f %.5f %.5f %.5f\n", key.frame, key.value[0], key.value[1], key.value[2],
                                key.value[3]);
            }
        }
    }
    if (const auto at = std::find(args.begin(), args.end(), "--node-bounds"); at != args.end()) {
        // Bounds in the cab shape's space of the named nodes' first-level
        // geometry and the order of their draws: --node-bounds A,B,...
        const std::string wanted = at + 1 != args.end() ? lower(*(at + 1)) : std::string();
        for (std::size_t d = 0; d < model.draws.size(); ++d) {
            const auto& draw = model.draws[d];
            if (draw.level != 0 || draw.matrix_index < 0 || static_cast<std::size_t>(draw.matrix_index) >= model.matrices.size()) continue;
            const auto name = lower(model.matrices[draw.matrix_index].name);
            if (wanted != "*" && ("," + wanted + ",").find("," + name + ",") == std::string::npos) continue; // "*": every node
            // The node chain to the root (MSTS row-vector matrices).
            float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
            float uv_lo[2] = {1e9f, 1e9f}, uv_hi[2] = {-1e9f, -1e9f};
            unsigned alpha_lo = 255, alpha_hi = 0;
            for (std::uint32_t k = 0; k < draw.index_count; ++k) {
                const auto index = model.indices[draw.first_index + k];
                if (index >= model.vertices.size()) continue;
                const auto& vertex = model.vertices[index];
                for (int c = 0; c < 2; ++c) {
                    uv_lo[c] = (std::min)(uv_lo[c], vertex.uv[c]);
                    uv_hi[c] = (std::max)(uv_hi[c], vertex.uv[c]);
                }
                alpha_lo = (std::min)(alpha_lo, vertex.colour1 >> 24);
                alpha_hi = (std::max)(alpha_hi, vertex.colour1 >> 24);
                float p[3] = {model.vertices[index].position[0], model.vertices[index].position[1], model.vertices[index].position[2]};
                std::int32_t node = draw.matrix_index;
                for (std::size_t guard = 0; node >= 0 && guard <= model.matrices.size(); ++guard) {
                    const auto& m = model.matrices[node].values;
                    const float q[3] = {p[0] * m[0] + p[1] * m[3] + p[2] * m[6] + m[9], p[0] * m[1] + p[1] * m[4] + p[2] * m[7] + m[10],
                                        p[0] * m[2] + p[1] * m[5] + p[2] * m[8] + m[11]};
                    p[0] = q[0];
                    p[1] = q[1];
                    p[2] = q[2];
                    node = model.hierarchy[node];
                }
                for (int c = 0; c < 3; ++c) {
                    lo[c] = (std::min)(lo[c], p[c]);
                    hi[c] = (std::max)(hi[c], p[c]);
                }
            }
            const auto& state = model.primitive_states[draw.primitive_state_index];
            const auto image = state.texture_count && state.texture_index < model.textures.size() ? static_cast<int>(model.textures[state.texture_index].image_index) : -1;
            const int material = state.vertex_state_index >= 0 && static_cast<std::size_t>(state.vertex_state_index) < model.vertex_states.size()
                ? model.vertex_states[state.vertex_state_index].light_material_index
                : 0;
            std::printf("draw %zu %s image %d shader %u (%s) material %d z_bias %.3f zbuf %u alpha_test %u: x %.3f..%.3f y %.3f..%.3f z %.4f..%.4f"
                        " uv %.3f..%.3f / %.3f..%.3f vertex alpha %u..%u\n",
                        d, model.matrices[draw.matrix_index].name.c_str(), image, state.shader_index,
                        state.shader_index < model.shader_names.size() ? model.shader_names[state.shader_index].c_str() : "?", material,
                        state.z_bias, state.z_buffer_mode, state.alpha_test_mode, lo[0], hi[0], lo[1], hi[1], lo[2], hi[2], uv_lo[0], uv_hi[0], uv_lo[1], uv_hi[1],
                        alpha_lo, alpha_hi);
        }
    }
    if (std::find(args.begin(), args.end(), "--image-nodes") != args.end()) {
        // Which nodes each image is drawn on (first distance level).
        std::map<std::uint32_t, std::set<std::string>> by_image;
        for (const auto& draw : model.draws) {
            if (draw.level != 0 || draw.primitive_state_index >= model.primitive_states.size()) continue;
            const auto& state = model.primitive_states[draw.primitive_state_index];
            if (state.texture_count == 0 || state.texture_index >= model.textures.size()) continue;
            const auto image = model.textures[state.texture_index].image_index;
            const auto node = draw.matrix_index >= 0 && static_cast<std::size_t>(draw.matrix_index) < model.matrices.size()
                ? model.matrices[draw.matrix_index].name
                : std::string("?");
            by_image[image].insert(node + " (" + std::to_string(model.shader_names.size() > state.shader_index ? state.shader_index : 0)
                                   + ":" + (state.shader_index < model.shader_names.size() ? model.shader_names[state.shader_index] : "?") + ")");
        }
        for (const auto& [image, names] : by_image) {
            std::printf("image %u nodes:", image);
            for (const auto& name : names) std::printf(" %s", name.c_str());
            std::printf("\n");
        }
    }
}

} // namespace

int cab_check(const core::Vfs& vfs, const std::vector<std::string>& args) {
    if (args.size() < 2) {
        std::fprintf(stderr, "--cab <TRAINSET folder> <eng>\n");
        return 2;
    }
    const auto def = formats::load_wagon(vfs, args[0], args[1], true);
    if (!def.ok() || !def.engine || def.engine->cabin.empty()) {
        std::fprintf(stderr, "%s/%s: no engine with a Cabin\n", args[0].c_str(), args[1].c_str());
        return 2;
    }
    const auto eng = formats::wagon_path(args[0], args[1], true);
    auto shape = eng.parent().resolve(def.engine->cabin);
    if (!shape) return 2;
    auto sd = shape->with_extension(".sd");
    if (core::fold_case(std::string(shape->extension())) == ".repaint") {
        const auto text = vfs.read(*shape);
        const auto repaint = text ? formats::parse_repaint(*text) : formats::Repaint{};
        if (!repaint.ok()) {
            std::fprintf(stderr, "%s: not a repaint\n", std::string(shape->str()).c_str());
            return 2;
        }
        const auto base = shape->parent();
        shape = base.resolve(repaint.shape);
        sd = repaint.description.empty() ? shape->with_extension(".sd") : *base.resolve(repaint.description);
        std::printf("repaint: shape %s, %zu texture replacements\n", repaint.shape.c_str(), repaint.textures.size());
    }
    std::printf("cab shape %s\ncab sd    %s\n", std::string(shape->str()).c_str(), std::string(sd.str()).c_str());
    const auto cab = formats::load_cab_description(vfs, sd);
    if (!cab.ok()) {
        std::fprintf(stderr, "sd: %s\n", cab.error.c_str());
        return 2;
    }
    const auto model = load_shape_model(vfs, *shape);
    if (!model.ok()) {
        std::fprintf(stderr, "shape: %s\n", model.error.c_str());
        return 2;
    }
    std::map<std::string, std::size_t> nodes;
    for (std::size_t i = 0; i < model.matrices.size(); ++i) nodes[lower(model.matrices[i].name)] = i;
    // The shape's images, by index (TextureChanges name them by it).
    for (std::size_t i = 0; i < model.images.size(); ++i) std::printf("image %zu: %s\n", i, model.images[i].string().c_str());
    std::size_t identity = 0;
    for (std::size_t i = 0; i < model.textures.size(); ++i) identity += model.textures[i].image_index == i ? 1 : 0;
    std::printf("textures: %zu, %zu of them name the image of their own index\n", model.textures.size(), identity);
    report_shape(model, args);
    std::printf("shape: %zu nodes, %zu animations", model.matrices.size(), model.animations.size());
    if (!model.animations.empty()) std::printf(" (first: %u frames)", model.animations[0].frame_count);
    std::printf("\n");
    std::size_t bound = 0;
    std::vector<std::string> missing;
    for (const auto& s : cab.switches) {
        if (nodes.count(lower(s.name))) ++bound;
        else missing.push_back("switch " + std::to_string(s.id) + " " + s.name);
    }
    std::printf("switches: %zu, bound to a node: %zu\n", cab.switches.size(), bound);
    bound = 0;
    for (const auto& d : cab.displays) {
        if (nodes.count(lower(d.name))) ++bound;
        else if (d.type != formats::CabDisplayType::screen) missing.push_back("display " + std::to_string(d.id) + " " + d.name);
    }
    std::printf("displays: %zu, bound to a node: %zu\n", cab.displays.size(), bound);
    std::printf("lights %zu, texture changes %zu, animations %zu, signal lights %zu (scripted %d)\n", cab.lights.size(),
                cab.texture_changes.size(), cab.animations.size(), cab.signalization.lights.size(),
                cab.signalization.scripted ? 1 : 0);
    for (const auto& light : cab.signalization.lights) {
        if (!nodes.count(lower(light))) missing.push_back("signal light " + light);
    }
    for (std::size_t i = 0; i < missing.size() && i < 30; ++i) std::printf("  no node: %s\n", missing[i].c_str());

    // Where the seat is in the shape: the surfaces straight below and above
    // each chair position (the nearest distance level).
    const auto tris = triangles(model);
    float lo[3] = {1e9f, 1e9f, 1e9f};
    float hi[3] = {-1e9f, -1e9f, -1e9f};
    for (const auto& t : tris) {
        for (const auto& p : t) {
            for (int a = 0; a < 3; ++a) {
                lo[a] = (std::min)(lo[a], p[a]);
                hi[a] = (std::max)(hi[a], p[a]);
            }
        }
    }
    std::printf("shape bounds: x %.2f..%.2f  y %.2f..%.2f  z %.2f..%.2f\n", lo[0], hi[0], lo[1], hi[1], lo[2], hi[2]);
    for (const auto& chair : cab.chairs) {
        auto report = [&](const char* what, const std::array<float, 3>& p) {
            std::vector<float> hits;
            for (const auto& t : tris) {
                if (const auto y = height_at(t, p[0], p[2])) hits.push_back(*y);
            }
            std::sort(hits.begin(), hits.end());
            float below = -1e9f;
            float above = 1e9f;
            for (const auto y : hits) {
                if (y <= p[1]) below = y;
                else if (y < above) above = y;
            }
            std::printf("%s (%.2f %.2f %.2f): surface below %s, above %s; all surfaces here:", what, p[0], p[1], p[2],
                        below > -1e8f ? std::to_string(below).c_str() : "none",
                        above < 1e8f ? std::to_string(above).c_str() : "none");
            for (std::size_t i = 0; i < hits.size() && i < 16; ++i) std::printf(" %.2f", hits[i]);
            std::printf("\n");
        };
        report("seat Pos1", chair.seated);
        report("standing Pos2", chair.standing);
    }
    // The chairs (InteriorChairs): none, and the engineer sits at the cab
    // shape's origin (a cab whose .sd lost its InteriorGeometryInfo).
    std::printf("chairs: %zu\n", cab.chairs.size());
    for (const auto& chair : cab.chairs) {
        std::printf("chair at (%.2f %.2f %.2f), seated (%.2f %.2f %.2f), head out window %s\n", chair.position[0], chair.position[1],
                    chair.position[2], chair.seated[0], chair.seated[1], chair.seated[2],
                    chair.head_out_window.empty() ? "-" : chair.head_out_window.c_str());
    }
    for (const auto& window : cab.windows) {
        const auto it = nodes.find(lower(window.name));
        bool animated = false;
        if (it != nodes.end()) {
            for (const auto& a : model.animations)
                for (const auto& n : a.nodes)
                    if (n.matrix_index == static_cast<std::int32_t>(it->second)) animated = true;
        }
        std::printf("window %s (opens %d) head out at (%.2f %.2f %.2f): node %s%s\n", window.name.c_str(),
                    window.can_open ? 1 : 0, window.head_out[0], window.head_out[1], window.head_out[2],
                    it != nodes.end() ? "yes" : "no", animated ? ", animated" : "");
    }
    for (const auto& door : cab.doors) {
        const auto it = nodes.find(lower(door.name));
        bool animated = false;
        if (it != nodes.end()) {
            for (const auto& a : model.animations) {
                for (const auto& n : a.nodes) {
                    if (n.matrix_index == static_cast<std::int32_t>(it->second)) animated = true;
                }
            }
        }
        std::printf("door %s (%s - %s) at (%.2f %.2f %.2f): node %s%s\n", door.name.c_str(), door.from.c_str(),
                    door.to.c_str(), door.position[0], door.position[1], door.position[2],
                    it != nodes.end() ? "yes" : "no", animated ? ", animated" : "");
    }
    // Rooms and sound proofing (docs/sound.md): the share of an outside sound
    // heard in each room with everything shut, the windows open, all open;
    // and between the rooms with everything shut.
    if (!cab.areas.empty()) {
        const audio::InteriorAcoustics rooms(cab);
        const std::vector<float> doors_shut(cab.doors.size(), 0.0f), doors_open(cab.doors.size(), 1.0f);
        const std::vector<float> windows_shut(cab.windows.size(), 0.0f), windows_open(cab.windows.size(), 1.0f);
        constexpr int out = audio::InteriorAcoustics::outside;
        for (std::size_t r = 0; r < cab.areas.size(); ++r) {
            const auto& area = cab.areas[r];
            const int room = static_cast<int>(r);
            std::printf("room %s (%.2f %.2f .. %.2f %.2f): outside heard %.2f shut, %.2f windows open, %.2f all open;",
                        area.name.c_str(), area.x1, area.z1, area.x2, area.z2,
                        rooms.transmission(room, out, doors_shut, windows_shut),
                        rooms.transmission(room, out, doors_shut, windows_open),
                        rooms.transmission(room, out, doors_open, windows_open));
            for (std::size_t s = 0; s < cab.areas.size(); ++s) {
                if (s == r) continue;
                std::printf(" from %s %.2f", cab.areas[s].name.c_str(),
                            rooms.transmission(static_cast<int>(s), room, doors_shut, windows_shut));
            }
            std::printf("\n");
        }
        for (const auto& window : cab.windows) {
            const int room = window.has_position ? rooms.room_at(window.position[0], window.position[2]) : out;
            std::printf("window %s: room %s, SoundProof %.2f / %.2f\n", window.name.c_str(),
                        room == out ? "none" : cab.areas[static_cast<std::size_t>(room)].name.c_str(), window.sound_closed,
                        window.sound_open);
        }
        for (const auto& door : cab.doors)
            std::printf("door %s: SoundProof %.2f / %.2f%s\n", door.name.c_str(), door.sound_closed, door.sound_open,
                        door.opened ? ", opened" : "");
    }
    return 0;
}

// openrts-train-check <root> --prim-flags <virtual folder>: the prim_state
// flags (the first field, RTS reads it as hex; bit 0x100: drawn unlit,
// 0x4B042C) of every .s in the folder, with the shapes that set any.
int prim_flags_check(const core::Vfs& vfs, const std::vector<std::string>& args) {
    const auto folder = args.empty() ? std::nullopt : core::VirtualPath::parse(args[0]);
    if (!folder) {
        std::fprintf(stderr, "--prim-flags <virtual folder>\n");
        return 2;
    }
    std::map<std::uint32_t, std::size_t> counts;
    std::map<std::uint32_t, std::vector<std::string>> shapes;
    std::size_t files = 0;
    for (const auto& item : vfs.list(*folder)) {
        const auto& entry = item.path;
        if (item.directory || core::fold_case(std::string(entry.extension())) != ".s") continue;
        const auto body = formats::load_binary_shape_body(vfs, entry);
        if (!body.ok()) continue;
        const auto model = formats::parse_binary_shape_model(*body.body);
        ++files;
        std::set<std::uint32_t> seen;
        for (const auto& state : model.primitive_states) {
            ++counts[state.flags];
            if (state.flags != 0 && seen.insert(state.flags).second) shapes[state.flags].push_back(std::string(entry.filename()));
        }
    }
    std::printf("%zu shapes\n", files);
    for (const auto& [flags, count] : counts) {
        std::printf("flags %08X: %zu prim_states", flags, count);
        if (const auto it = shapes.find(flags); it != shapes.end()) {
            std::printf(" in %zu shapes:", it->second.size());
            for (std::size_t i = 0; i < it->second.size() && i < 8; ++i) std::printf(" %s", it->second[i].c_str());
        }
        std::printf("\n");
    }
    return 0;
}

// openrts-train-check <root> --shape <virtual .s path> [--image-nodes] [--node-bounds A,B]
int shape_check(const core::Vfs& vfs, const std::vector<std::string>& args) {
    const auto path = args.empty() ? std::nullopt : core::VirtualPath::parse(args[0]);
    if (!path) {
        std::fprintf(stderr, "--shape <virtual path of a .s>\n");
        return 2;
    }
    const auto model = load_shape_model(vfs, *path);
    if (!model.ok()) {
        std::fprintf(stderr, "shape: %s\n", model.error.c_str());
        return 2;
    }
    for (std::size_t i = 0; i < model.images.size(); ++i) std::printf("image %zu: %s\n", i, model.images[i].string().c_str());
    // Each texture: its image and filter (MipLinear, Point, ...: RTS sets the
    // GL min and mag filters to it, so Point reads texels sharp up close).
    for (std::size_t i = 0; i < model.textures.size(); ++i) {
        const auto& t = model.textures[i];
        const auto image = t.image_index < model.images.size() ? model.images[t.image_index].string() : std::string("?");
        const auto filter = t.filter_mode_index < model.filter_names.size() ? model.filter_names[t.filter_mode_index] : std::string("?");
        std::printf("texture %zu: image %u (%s), filter %s, lod bias %.2f\n", i, t.image_index, image.c_str(), filter.c_str(),
                    t.mipmap_lod_bias);
    }
    // Each primitive state: its texture's image, shader and light material
    // (-5 normal, -8 FullBright, -11 half bright...) and flags.
    for (std::size_t i = 0; i < model.primitive_states.size(); ++i) {
        const auto& p = model.primitive_states[i];
        const auto image = p.texture_index < model.textures.size() && model.textures[p.texture_index].image_index < model.images.size()
                               ? model.images[model.textures[p.texture_index].image_index].string()
                               : std::string("-");
        const auto shader = p.shader_index < model.shader_names.size() ? model.shader_names[p.shader_index] : std::string("?");
        const int material = p.vertex_state_index >= 0 && static_cast<std::size_t>(p.vertex_state_index) < model.vertex_states.size()
                                 ? model.vertex_states[static_cast<std::size_t>(p.vertex_state_index)].light_material_index
                                 : -5;
        std::printf("prim state %zu: %s, shader %s, light material %d, flags 0x%X, alpha test %u, z-buffer %u\n", i, image.c_str(),
                    shader.c_str(), material, p.flags, p.alpha_test_mode, p.z_buffer_mode);
    }
    // --draw-order: the nearest level's draws in the shape's order (RTS draws
    // a cab so, unsorted), each one's prim state and node.
    if (std::find(args.begin(), args.end(), "--draw-order") != args.end()) {
        for (std::size_t d = 0; d < model.draws.size(); ++d) {
            const auto& draw = model.draws[d];
            if (draw.level != 0) continue;
            const auto node = draw.matrix_index >= 0 && static_cast<std::size_t>(draw.matrix_index) < model.matrices.size()
                                  ? model.matrices[static_cast<std::size_t>(draw.matrix_index)].name
                                  : std::string("-");
            std::printf("draw %zu: prim state %u, node %s, %u indices\n", d, draw.primitive_state_index, node.c_str(), draw.index_count);
        }
    }
    report_shape(model, args);
    // The animated nodes (a second argument: only names containing it):
    // what a FreeAnimation's ChildNodes can move.
    const std::string filter = args.size() > 1 ? core::fold_case(args[1]) : std::string();
    for (std::size_t a = 0; a < model.animations.size(); ++a) {
        for (const auto& node : model.animations[a].nodes) {
            const auto m = static_cast<std::size_t>(node.matrix_index);
            const auto name = m < model.matrices.size() ? model.matrices[m].name : std::string("?");
            if (!filter.empty() && core::fold_case(name).find(filter) == std::string::npos) continue;
            std::printf("animation %zu node %s: %zu position keys, %zu rotation keys", a, name.c_str(), node.positions.size(),
                        node.rotations.size());
            // The first and the last rotation: equal, the keys make a whole
            // round (there and back); else one way.
            if (!node.rotations.empty()) {
                const auto& f = node.rotations.front();
                const auto& l = node.rotations.back();
                std::printf(", frames %u..%u, first (%.3f %.3f %.3f %.3f) last (%.3f %.3f %.3f %.3f)", f.frame, l.frame, f.value[0], f.value[1],
                            f.value[2], f.value[3], l.value[0], l.value[1], l.value[2], l.value[3]);
            }
            std::printf("\n");
        }
    }
    std::printf("shape: %zu nodes, %zu draws\n", model.matrices.size(), model.draws.size());
    return 0;
}

// openrts-train-check <root> --tail-discs [all]: every freight car's tail
// disc (assets/tail_disc.hpp): its own (assets::own_tail_disc),
// how far off the car's face there; or the place found for the shared one,
// or that there is none. `all`: every car, else the sums and the cars with
// no place.
int tail_disc_survey(const core::Vfs& vfs, const std::vector<std::string>& args) {
    const bool all = std::find(args.begin(), args.end(), "all") != args.end();
    if (const auto disc = core::VirtualPath::parse("GLOBAL/SHAPES/DISK.s")) {
        const auto loaded = assets::load_msts_shape(vfs, *disc);
        if (loaded.model.ok()) {
            const auto& low = loaded.model.bounds_low;
            const auto& high = loaded.model.bounds_high;
            std::printf("DISK.s: x %.3f..%.3f y %.3f..%.3f z %.3f..%.3f\n", low[0], high[0], low[1], high[1], low[2], high[2]);
        }
    }
    const auto set = core::VirtualPath::parse("TRAINS/TRAINSET");
    if (!set) return 2;
    std::size_t cars = 0, own = 0, other = 0, both = 0, one = 0, none = 0;
    std::map<std::string, bool> engines;
    const auto has_engine = [&](const std::string& folder) {
        const auto [at, fresh] = engines.try_emplace(folder, false);
        if (fresh) at->second = assets::engine_folder(vfs, folder);
        return at->second;
    };
    std::map<int, std::size_t> off; // cm the content's discs stand off the face
    std::map<std::string, std::optional<assets::TailDiscPlaces>> shapes;
    for (const auto& folder : vfs.list(*set)) {
        if (!folder.directory) continue;
        const std::string folder_name(folder.path.filename());
        for (const auto& entry : vfs.list(folder.path)) {
            const std::string name(entry.path.filename());
            if (entry.directory || name.size() < 5 || core::fold_case(name.substr(name.size() - 4)) != ".wag") continue;
            const auto stem = name.substr(0, name.size() - 4);
            const auto wagon = formats::load_wagon(vfs, folder_name, stem, false);
            if (!wagon.ok() || wagon.shape.empty() || wagon.kind != formats::WagonKind::freight || wagon.engine) continue;
            const auto shape = core::VirtualPath::parse(folder.path.str() + "/" + wagon.shape);
            if (!shape) continue;
            ++cars;
            const bool seen = shapes.contains(shape->key());
            if (!seen) {
                std::optional<assets::TailDiscPlaces> places;
                const auto loaded = assets::load_msts_shape(vfs, *shape);
                formats::ExteriorDetails details;
                if (const auto bytes = vfs.read(formats::shape_description(vfs, *shape))) details = formats::parse_exterior_details(*bytes);
                bool named = false;
                for (const auto& object : details.wagon_objects) {
                    if (!assets::own_tail_disc(object)) continue;
                    named = true;
                    if (!loaded.model.ok()) continue;
                    const bool front = object.position[2] > 0.0f;
                    const auto face = assets::car_end_face(loaded.model, front, object.position[0], object.position[1]);
                    if (face) ++off[static_cast<int>(std::lround((front ? object.position[2] - *face : *face - object.position[2]) * 100.0f))];
                    else ++off[9999];
                    if (all) std::printf("own   %s/%s %s x %.2f y %.2f z %.2f face %.2f\n", folder_name.c_str(), stem.c_str(), front ? "front" : "rear",
                                         object.position[0], object.position[1], object.position[2], face ? *face : 0.0f);
                }
                if (!named && (!assets::takes_shared_tail_disc(wagon, details) || has_engine(folder_name))) {
                    ++other;
                    continue;
                }
                if (!named) places = loaded.model.ok() ? assets::tail_disc_places(loaded.model) : assets::TailDiscPlaces{};
                shapes.emplace(shape->key(), places);
            }
            const auto& places = shapes.at(shape->key());
            if (!places) {
                ++own;
                continue;
            }
            const int count = (places->front ? 1 : 0) + (places->rear ? 1 : 0);
            ++(count == 2 ? both : count == 1 ? one : none);
            if (!seen && (all || count < 2)) {
                std::printf("%s %s/%s", count == 2 ? "found" : count == 1 ? "ONE  " : "NONE ", folder_name.c_str(), stem.c_str());
                for (const auto* p : {&places->front, &places->rear})
                    if (*p) std::printf("  (%.2f %.2f %.2f)", (**p)[0], (**p)[1], (**p)[2]);
                std::printf("\n");
            }
        }
    }
    std::printf("freight cars %zu: %zu with a disc of their own, %zu engines' sections and cars with lamps; a place found at both ends %zu, at one %zu, "
                "at none %zu\n", cars, own, other, both, one, none);
    std::printf("the content's discs off the car's face, cm: count\n");
    for (const auto& [cm, count] : off) std::printf("  %d: %zu\n", cm, count);
    return 0;
}

// openrts-train-check <root> --wheel-profile <virtual .s path> [verts
// [node]]: each WHEELS* node of the nearest level: its axle's height, its
// geometry's box in its own space, and across the wheel (|x| in 1 cm bands)
// the largest radius about the axle, to tell the tread from the flange.
int wheel_profile(const core::Vfs& vfs, const std::vector<std::string>& args) {
    const auto path = args.empty() ? std::nullopt : core::VirtualPath::parse(args[0]);
    if (!path) {
        std::fprintf(stderr, "--wheel-profile <virtual path of a .s> [verts [node]]\n");
        return 2;
    }
    const auto model = load_shape_model(vfs, *path);
    if (!model.ok()) {
        std::fprintf(stderr, "shape: %s\n", model.error.c_str());
        return 2;
    }
    const auto wheels = formats::shape_wheels(model);
    for (std::size_t m = 0; m < wheels.size(); ++m) {
        if (!wheels[m].drawn()) continue;
        std::array<float, 3> lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
        std::map<int, std::pair<float, int>> bands; // |x| cm: the largest radius, vertices
        for (const auto& draw : model.draws) {
            if (draw.level != 0 || draw.matrix_index != static_cast<std::int32_t>(m)) continue;
            for (std::uint32_t k = 0; k < draw.index_count && draw.first_index + k < model.indices.size(); ++k) {
                const auto index = model.indices[draw.first_index + k];
                if (index >= model.vertices.size()) continue;
                const auto& p = model.vertices[index].position;
                for (int c = 0; c < 3; ++c) {
                    lo[c] = (std::min)(lo[c], p[c]);
                    hi[c] = (std::max)(hi[c], p[c]);
                }
                auto& band = bands[static_cast<int>(std::lround(std::abs(p[0]) * 100.0f))];
                band.first = (std::max)(band.first, std::hypot(p[1], p[2]));
                ++band.second;
            }
        }
        // The axle along the car (the translations up the chain, as TrainView's).
        float along = 0.0f;
        for (std::size_t n = m, guard = 0; n < model.matrices.size() && guard <= model.matrices.size(); ++guard) {
            along += model.matrices[n].values[11];
            const auto parent = n < model.hierarchy.size() ? model.hierarchy[n] : -1;
            if (parent < 0) break;
            n = static_cast<std::size_t>(parent);
        }
        std::printf("%s (node %zu): axle %.3f at z %.3f, tread %.3f; x %.3f..%.3f y %.3f..%.3f z %.3f..%.3f\n", model.matrices[m].name.c_str(),
                    m, wheels[m].axle, along, wheels[m].tread, lo[0], hi[0], lo[1], hi[1], lo[2], hi[2]);
        for (const auto& [cm, band] : bands)
            if (band.first > 0.2f) std::printf("  |x| %.2f: r %.3f (%d)\n", cm / 100.0f, band.first, band.second);
        // "verts [node]": the first node's points (or that node's; x >= 0)
        // once each.
        const bool this_node = args.size() < 3 || std::strtoul(args[2].c_str(), nullptr, 10) == m;
        if (args.size() > 1 && args[1] == "verts" && this_node) {
            std::set<std::array<int, 3>> seen;
            for (const auto& draw : model.draws) {
                if (draw.level != 0 || draw.matrix_index != static_cast<std::int32_t>(m)) continue;
                for (std::uint32_t k = 0; k < draw.index_count && draw.first_index + k < model.indices.size(); ++k) {
                    const auto index = model.indices[draw.first_index + k];
                    if (index >= model.vertices.size()) continue;
                    const auto& p = model.vertices[index].position;
                    if (p[0] < 0.0f) continue;
                    const std::array<int, 3> key{static_cast<int>(std::lround(p[0] * 1000.0f)), static_cast<int>(std::lround(p[1] * 1000.0f)),
                                                 static_cast<int>(std::lround(p[2] * 1000.0f))};
                    if (seen.insert(key).second)
                        std::printf("    %.3f %.3f %.3f  r %.3f  uv %.3f %.3f\n", p[0], p[1], p[2], std::hypot(p[1], p[2]),
                                    model.vertices[index].uv[0], model.vertices[index].uv[1]);
                }
            }
            break;
        }
    }
    return 0;
}

// openrts-train-check <root> --wheels [all] [margin m]: every .eng and .wag
// of TRAINS/TRAINSET, how the viewer puts it on the rails (TrainView's lift:
// the axle node, WheelRadius against the drawn wheel), by the rule before
// 2026-12-03 (the drawn wheel's half height, only a WheelRadius larger by
// over 5 cm) and the one now (formats::rail_radius: the tread, either way).
// Prints the cars whose lift changes (all of them with `all`), a summary
// and how far the drawn treads are from WheelRadius.
int wheel_survey(const core::Vfs& vfs, const std::vector<std::string>& args) {
    const bool all = std::find(args.begin(), args.end(), "all") != args.end();
    float margin = formats::rail_radius_margin;
    for (const auto& arg : args)
        if (arg != "all") margin = static_cast<float>(std::atof(arg.c_str()));
    std::map<int, std::size_t> off_by; // cm: cars
    std::size_t no_tread = 0;
    constexpr float rail_top = 0.325f; // TrainView's
    const auto set = core::VirtualPath::parse("TRAINS/TRAINSET");
    if (!set) return 2;
    std::size_t cars = 0, measured = 0, changed = 0, lower = 0, higher = 0;
    std::map<std::string, std::vector<formats::ShapeWheel>> shapes; // by shape key
    std::printf("%-58s %6s %6s %6s %7s %7s %7s\n", "car", "radius", "half", "tread", "lift", "now", "change");
    for (const auto& folder : vfs.list(*set)) {
        if (!folder.directory) continue;
        const std::string folder_name(folder.path.filename());
        for (const auto& entry : vfs.list(folder.path)) {
            const std::string name(entry.path.filename());
            if (entry.directory || name.size() < 5) continue;
            const auto ext = core::fold_case(name.substr(name.size() - 4));
            if (ext != ".eng" && ext != ".wag") continue;
            const auto stem = name.substr(0, name.size() - 4);
            const auto wagon = formats::load_wagon(vfs, folder_name, stem, ext == ".eng");
            if (!wagon.ok() || wagon.shape.empty()) continue;
            ++cars;
            const auto shape = core::VirtualPath::parse(folder.path.str() + "/" + wagon.shape);
            if (!shape) continue;
            auto found = shapes.find(shape->key());
            if (found == shapes.end()) {
                std::vector<formats::ShapeWheel> wheels;
                if (const auto model = load_shape_model(vfs, *shape); model.ok()) {
                    wheels = formats::shape_wheels(model);
                    // The axle node as TrainView picks it: the first node of
                    // each WHEELS* name that is a wheel, the lowest of them; its wheel first.
                    std::vector<std::string> names;
                    std::size_t axle = model.matrices.size();
                    for (std::size_t m = 0; m < model.matrices.size() && !wheels.empty(); ++m) {
                        const auto lowered = core::fold_case(model.matrices[m].name);
                        if (!lowered.starts_with("wheels") || std::find(names.begin(), names.end(), lowered) != names.end()) continue;
                        names.push_back(lowered);
                        if (!formats::rail_wheel(wheels[m])) continue;
                        if (axle == model.matrices.size() || wheels[m].axle < wheels[axle].axle) axle = m;
                    }
                    if (axle < wheels.size()) {
                        const auto chosen = wheels[axle];
                        wheels = {chosen};
                    } else {
                        wheels.clear();
                    }
                }
                found = shapes.emplace(shape->key(), std::move(wheels)).first;
            }
            if (found->second.empty()) continue;
            const auto& wheel = found->second.front();
            ++measured;
            const float radius = wagon.wheel_radius;
            // Before: half the drawn height, a larger WheelRadius only.
            float before = radius;
            if (wheel.drawn()) {
                const float height = wheel.high - wheel.low;
                if (height > 0.3f && height < 2.0f) {
                    const float half = 0.5f * height;
                    if (radius <= 0.05f || radius - half > 0.05f) before = half;
                }
            }
            // Now: formats::rail_radius (the tread, either way).
            const float now = formats::rail_radius(wheel, radius, margin).radius;
            if (wheel.tread > 0.15f && radius > 0.05f) ++off_by[static_cast<int>(std::lround((wheel.tread - radius) * 100.0f))];
            else ++no_tread;
            const auto lift = [&](const float r) { return r > 0.05f ? std::clamp(rail_top - (wheel.axle - r), 0.1f, 0.5f) : 0.0f; };
            const float a = lift(before), b = lift(now);
            const bool differs = std::abs(a - b) > 0.005f;
            if (differs) {
                ++changed;
                if (b < a) ++lower;
                else ++higher;
            }
            if (differs || all)
                std::printf("%-58s %6.3f %6.3f %6.3f %7.3f %7.3f %+7.3f\n", (folder_name + "/" + name).c_str(), radius,
                            wheel.drawn() ? 0.5f * (wheel.high - wheel.low) : 0.0f, wheel.tread, a, b, b - a);
        }
    }
    std::printf("cars %zu, with a drawn axle %zu; the lift changes on %zu (%zu lower, %zu higher)\n", cars, measured, changed, lower, higher);
    std::printf("the tread less WheelRadius (cm: cars); %zu without a tread or WheelRadius\n", no_tread);
    for (const auto& [cm, count] : off_by) std::printf("  %+d: %zu\n", cm, count);
    return 0;
}

} // namespace openrts
