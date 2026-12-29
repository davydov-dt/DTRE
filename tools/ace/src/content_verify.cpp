// openrts-content-verify: checks a converted (glTF + KTX2 + JSON5 sidecars)
// staging tree against the original installation.
//
//   openrts-content-verify <install-root> <stage-root> [--under <subdir>]
//                          [--models] [--sidecars] [--textures] [--quiet]
//
// Models: every .s is parsed and compared 1:1 (nodes, material states,
// draws, per-draw triangles, levels, animations, wheels, bounds) with its
// staged glTF imported by assets::import_gltf.
// Sidecars: every .sd / .repaint parses to the same data as its staged .json5.
// Textures: every staged .ktx2 decodes through formats::decode_ktx2 (BasisLZ).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/assets/gltf_import.hpp>
#include <openrts/assets/model.hpp>
#include <openrts/assets/msts_shape_import.hpp>
#include <openrts/core/core.hpp>
#include <openrts/formats/cab_description.hpp>
#include <openrts/formats/ktx2_file.hpp>
#include <openrts/formats/sd_json5.hpp>
#include <openrts/formats/shape_binary.hpp>
#include <openrts/formats/shape_description.hpp>
#include <openrts/formats/shape_file.hpp>

namespace fs = std::filesystem;
using namespace openrts;

namespace {

std::string lower_ext(const fs::path& p) {
    std::string e = p.extension().string();
    for (auto& c : e)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return e;
}

std::string read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::string path_text(const fs::path& p) {
    const auto s = p.generic_u8string();
    return std::string(s.begin(), s.end());
}

// UTF-16LE with a BOM (old .sd files) to UTF-8; other text as it is.
std::string decoded_text(const std::string& bytes) {
    if (bytes.size() < 2 || static_cast<unsigned char>(bytes[0]) != 0xFF || static_cast<unsigned char>(bytes[1]) != 0xFE) return bytes;
    std::string out;
    const auto append = [&](std::uint32_t cp) {
        if (cp <= 0x7F) out.push_back(static_cast<char>(cp));
        else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    };
    for (std::size_t i = 2; i + 1 < bytes.size(); i += 2) {
        std::uint32_t unit = static_cast<unsigned char>(bytes[i]) | (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i + 1])) << 8);
        if (unit >= 0xD800 && unit <= 0xDBFF && i + 3 < bytes.size()) {
            const std::uint32_t low = static_cast<unsigned char>(bytes[i + 2]) | (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i + 3])) << 8);
            if (low >= 0xDC00 && low <= 0xDFFF) {
                unit = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
                i += 2;
            }
        }
        append(unit);
    }
    return out;
}

bool near(float a, float b, float tol = 2e-4f) {
    if (!std::isfinite(a) || !std::isfinite(b)) return std::isfinite(a) == std::isfinite(b);
    return std::abs(a - b) <= tol * std::max(1.0f, std::max(std::abs(a), std::abs(b)));
}

bool near3(const float* a, const float* b, float tol = 2e-4f) {
    return near(a[0], b[0], tol) && near(a[1], b[1], tol) && near(a[2], b[2], tol);
}

struct Compare {
    bool ok = true;
    std::string why;
    std::vector<std::string> notes;
    void fail(const std::string& text) {
        if (ok) why = text;
        ok = false;
    }
    void note(const std::string& text) {
        if (notes.size() < 8) notes.push_back(text);
    }
};

// Affine 3x4 matrix in the model's shape_matrix convention.
struct Affine {
    float m[3][4]{};
    static Affine identity() {
        Affine a;
        a.m[0][0] = a.m[1][1] = a.m[2][2] = 1.0f;
        return a;
    }
    static Affine of(const assets::NodeMatrix& node) {
        const auto& v = node.values;
        Affine a;
        for (int r = 0; r < 3; ++r) {
            a.m[r][0] = v[r];
            a.m[r][1] = v[3 + r];
            a.m[r][2] = v[6 + r];
            a.m[r][3] = v[9 + r];
        }
        return a;
    }
};

Affine multiply(const Affine& a, const Affine& b) {
    Affine out;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) out.m[r][c] = a.m[r][0] * b.m[0][c] + a.m[r][1] * b.m[1][c] + a.m[r][2] * b.m[2][c];
        out.m[r][3] = a.m[r][0] * b.m[0][3] + a.m[r][1] * b.m[1][3] + a.m[r][2] * b.m[2][3] + a.m[r][3];
    }
    return out;
}

Affine world_of(const assets::Model& model, int node) {
    Affine result = Affine::identity();
    std::size_t visited = 0;
    while (node >= 0 && static_cast<std::size_t>(node) < model.nodes.size() && visited++ <= model.nodes.size()) {
        result = multiply(Affine::of(model.nodes[static_cast<std::size_t>(node)]), result);
        node = model.parents[static_cast<std::size_t>(node)];
    }
    return result;
}

void world_point(const Affine& a, const float p[3], float out[3]) {
    for (int r = 0; r < 3; ++r) out[r] = a.m[r][0] * p[0] + a.m[r][1] * p[1] + a.m[r][2] * p[2] + a.m[r][3];
}

// The normal's direction in the model's space, normalized.
void world_normal(const Affine& a, const float n[3], float out[3]) {
    const float a00 = a.m[0][0], a01 = a.m[0][1], a02 = a.m[0][2];
    const float a10 = a.m[1][0], a11 = a.m[1][1], a12 = a.m[1][2];
    const float a20 = a.m[2][0], a21 = a.m[2][1], a22 = a.m[2][2];
    const float c00 = a11 * a22 - a12 * a21, c01 = -(a10 * a22 - a12 * a20), c02 = a10 * a21 - a11 * a20;
    const float c10 = -(a01 * a22 - a02 * a21), c11 = a00 * a22 - a02 * a20, c12 = -(a00 * a21 - a01 * a20);
    const float c20 = a01 * a12 - a02 * a11, c21 = -(a00 * a12 - a02 * a10), c22 = a00 * a11 - a01 * a10;
    const float det = a00 * c00 + a01 * c01 + a02 * c02;
    const float inverse[3][3] = {{c00 / det, c01 / det, c02 / det}, {c10 / det, c11 / det, c12 / det}, {c20 / det, c21 / det, c22 / det}};
    // inverse-transpose: C / det; normal' = inverse-transpose * n
    for (int r = 0; r < 3; ++r)
        out[r] = inverse[r][0] * n[0] + inverse[r][1] * n[1] + inverse[r][2] * n[2];
    const float length = std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
    if (!(length > 1e-12f)) {
        out[0] = 0.0f; out[1] = 1.0f; out[2] = 0.0f;
        return;
    }
    out[0] /= length; out[1] /= length; out[2] /= length;
}

bool near_vec3(const float a[3], const float b[3], float tol) {
    return std::abs(a[0] - b[0]) <= tol && std::abs(a[1] - b[1]) <= tol && std::abs(a[2] - b[2]) <= tol;
}

// Affinely compared in the model's space: node stretch/mirror may be baked
// into the glTF vertices by the importer while the drawn result is the same.
bool same_world_vertex(const assets::Vertex& a, const Affine& wa, const assets::Vertex& b, const Affine& wb, Compare& c,
                       const std::string& where) {
    float pa[3], pb[3];
    world_point(wa, a.position, pa);
    world_point(wb, b.position, pb);
    if (!near_vec3(pa, pb, 2e-4f)) {
        char text[200];
        std::snprintf(text, sizeof text, " position (%g %g %g) != (%g %g %g)", pa[0], pa[1], pa[2], pb[0], pb[1], pb[2]);
        c.fail(where + text);
        return false;
    }
    float na[3], nb[3];
    world_normal(wa, a.normal, na);
    world_normal(wb, b.normal, nb);
    if (!near_vec3(na, nb, 5e-3f)) {
        char text[300];
        std::snprintf(text, sizeof text, " normal (%g %g %g) != (%g %g %g) local (%g %g %g) vs (%g %g %g)", na[0], na[1], na[2], nb[0], nb[1], nb[2],
                      a.normal[0], a.normal[1], a.normal[2], b.normal[0], b.normal[1], b.normal[2]);
        c.fail(where + text);
        return false;
    }
    if (!near(a.uv[0], b.uv[0], 1e-4f) || !near(a.uv[1], b.uv[1], 1e-4f)) {
        char text[200];
        std::snprintf(text, sizeof text, " uv (%g %g) != (%g %g)", a.uv[0], a.uv[1], b.uv[0], b.uv[1]);
        c.fail(where + text);
        return false;
    }
    if (!near(a.uv2[0], b.uv2[0], 1e-4f) || !near(a.uv2[1], b.uv2[1], 1e-4f)) {
        char text[200];
        std::snprintf(text, sizeof text, " uv2 (%g %g) != (%g %g)", a.uv2[0], a.uv2[1], b.uv2[0], b.uv2[1]);
        c.fail(where + text);
        return false;
    }
    if (a.colour1 != b.colour1) { c.fail(where + " colour1"); return false; }
    if (a.colour2 != b.colour2) { c.fail(where + " colour2"); return false; }
    return true;
}

bool same_texture_slot(assets::TextureSlot const& a, assets::TextureSlot const& b, Compare& c, const std::string& where) {
    if (a.image != b.image) { c.fail(where + " image"); return false; }
    if (a.filter != b.filter) { c.fail(where + " filter"); return false; }
    if (!near(a.mip_bias, b.mip_bias, 1e-5f)) { c.fail(where + " mip_bias"); return false; }
    return true;
}

bool same_material(assets::Material const& a, assets::Material const& b, Compare& c, const std::string& where) {
    if (a.name != b.name) { c.fail(where + " name '" + a.name + "' != '" + b.name + "'"); return false; }
    if (a.shader != b.shader) { c.fail(where + " shader"); return false; }
    if (a.flags != b.flags) { c.fail(where + " flags"); return false; }
    if (!near(a.z_bias, b.z_bias, 1e-5f)) { c.fail(where + " z_bias"); return false; }
    if (a.alpha_test != b.alpha_test) { c.fail(where + " alpha_test"); return false; }
    if (a.z_buffer != b.z_buffer) { c.fail(where + " z_buffer"); return false; }
    if (a.texture_count != b.texture_count) { c.fail(where + " texture_count"); return false; }
    if (a.textures.size() != b.textures.size()) { c.fail(where + " texture slots count"); return false; }
    for (std::size_t k = 0; k < a.textures.size(); ++k)
        if (!same_texture_slot(a.textures[k], b.textures[k], c, where + " tex" + std::to_string(k))) return false;
    if (a.vertex_state != b.vertex_state) { c.fail(where + " vertex_state"); return false; }
    if (a.node != b.node) { c.fail(where + " node"); return false; }
    if (a.light_material != b.light_material) { c.fail(where + " light_material"); return false; }
    if (a.light_config != b.light_config) { c.fail(where + " light_config"); return false; }
    if (a.vertex_flags != b.vertex_flags) { c.fail(where + " vertex_flags"); return false; }
    return true;
}

bool same_animation(const assets::Animation& a, const assets::Animation& b, Compare& c, const std::string& where) {
    if (a.frame_count != b.frame_count) { c.fail(where + " frame_count " + std::to_string(a.frame_count) + " != " + std::to_string(b.frame_count)); return false; }
    if (a.frame_rate != b.frame_rate) { c.fail(where + " frame_rate " + std::to_string(a.frame_rate) + " != " + std::to_string(b.frame_rate)); return false; }
    if (a.nodes.size() != b.nodes.size()) { c.fail(where + " nodes count " + std::to_string(a.nodes.size()) + " != " + std::to_string(b.nodes.size())); return false; }
    for (std::size_t n = 0; n < a.nodes.size(); ++n) {
        const auto& na = a.nodes[n];
        const auto& nb = b.nodes[n];
        const auto w = where + " node" + std::to_string(n);
        if (na.name != nb.name) { c.fail(w + " name '" + na.name + "' != '" + nb.name + "'"); return false; }
        if (na.matrix_index != nb.matrix_index) { c.fail(w + " matrix_index " + std::to_string(na.matrix_index) + " != " + std::to_string(nb.matrix_index)); return false; }
        if (na.positions.size() != nb.positions.size()) { c.fail(w + " positions count"); return false; }
        for (std::size_t k = 0; k < na.positions.size(); ++k) {
            if (na.positions[k].frame != nb.positions[k].frame) { c.fail(w + " position frame"); return false; }
            if (!near3(na.positions[k].value, nb.positions[k].value, 2e-4f)) { c.fail(w + " position value"); return false; }
        }
        if (na.rotations.size() != nb.rotations.size()) { c.fail(w + " rotations count"); return false; }
        for (std::size_t k = 0; k < na.rotations.size(); ++k) {
            if (na.rotations[k].frame != nb.rotations[k].frame) { c.fail(w + " rotation frame"); return false; }
            const bool same = [&] {
                if (near(na.rotations[k].value[0], nb.rotations[k].value[0], 3e-3f) && near(na.rotations[k].value[1], nb.rotations[k].value[1], 3e-3f)
                    && near(na.rotations[k].value[2], nb.rotations[k].value[2], 3e-3f) && near(na.rotations[k].value[3], nb.rotations[k].value[3], 3e-3f)) return true;
                for (int q = 0; q < 4; ++q)
                    if (!near(na.rotations[k].value[q], -nb.rotations[k].value[q], 3e-3f)) return false;
                return true;
            }();
            if (!same) { c.fail(w + " rotation value"); return false; }
        }
    }
    return true;
}

// Animation frames where the animation actually changes a node's local pose
// (matrix 0 is never applied by RTS; constant keys are no-ops). Evaluates
// the whole animation because two animation nodes may bind one matrix.
bool animation_moves(const assets::Model& m, const std::size_t animation) {
    if (animation >= m.animations.size()) return false;
    const auto& anim = m.animations[animation];
    std::set<std::uint32_t> frames;
    frames.insert(0);
    for (const auto& node : anim.nodes) {
        if (node.matrix_index <= 0 || static_cast<std::size_t>(node.matrix_index) >= m.nodes.size()) continue;
        for (const auto& k : node.positions) frames.insert(k.frame);
        for (const auto& k : node.rotations) frames.insert(k.frame);
    }
    for (const auto frame : frames) {
        const auto posed = assets::animate_nodes(m, animation, static_cast<float>(frame));
        for (std::size_t i = 0; i < m.nodes.size() && i < posed.size(); ++i) {
            if (i == 0) continue;
            for (int k = 0; k < 12; ++k)
                if (!near(m.nodes[i].values[k], posed[i].values[k], 2e-4f)) return true;
        }
    }
    return false;
}

Affine animated_world(const assets::Model& m, const std::vector<formats::ShapeMatrix>& poses, int node) {
    Affine result = Affine::identity();
    std::size_t visited = 0;
    while (node >= 0 && static_cast<std::size_t>(node) < m.nodes.size() && visited++ <= m.nodes.size()) {
        result = multiply(Affine::of(poses[static_cast<std::size_t>(node)]), result);
        node = m.parents[static_cast<std::size_t>(node)];
    }
    return result;
}

Compare compare_models(const assets::Model& expected, const assets::Model& got) {
    Compare c;
    if (!got.ok()) { c.fail("import error: " + got.error); return c; }
    if (expected.second_uv != got.second_uv) { c.fail("second_uv"); return c; }
    if (expected.nodes.size() != got.nodes.size()) {
        c.fail("nodes count " + std::to_string(expected.nodes.size()) + " != " + std::to_string(got.nodes.size()));
        return c;
    }
    // Matrix 0 is never animated by RTS (formats::animate_matrices): the
    // glTF export leaves such no-op nodes out; drop them on both sides.
    const auto active_animations = [](const assets::Model& m) {
        std::vector<assets::Animation> list;
        for (const auto& animation : m.animations) {
            assets::Animation kept;
            kept.frame_count = animation.frame_count;
            kept.frame_rate = animation.frame_rate;
            for (const auto& node : animation.nodes)
                if (node.matrix_index > 0 && (!node.positions.empty() || !node.rotations.empty())) kept.nodes.push_back(node);
            if (!kept.nodes.empty()) list.push_back(std::move(kept));
        }
        return list;
    };
    for (std::size_t i = 0; i < expected.nodes.size(); ++i) {
        if (expected.nodes[i].name != got.nodes[i].name) {
            c.fail("node " + std::to_string(i) + " name '" + expected.nodes[i].name + "' != '" + got.nodes[i].name + "'");
            return c;
        }
    }
    if (expected.parents != got.parents) { c.fail("parents"); return c; }
    if (expected.images.size() != got.images.size()) {
        c.fail("images count " + std::to_string(expected.images.size()) + " != " + std::to_string(got.images.size()));
        return c;
    }
    for (std::size_t i = 0; i < expected.images.size(); ++i)
        if (expected.images[i] != got.images[i]) { c.fail("image " + std::to_string(i) + " '" + expected.images[i] + "' != '" + got.images[i] + "'"); return c; }
    if (expected.materials.size() != got.materials.size()) {
        c.fail("materials count " + std::to_string(expected.materials.size()) + " != " + std::to_string(got.materials.size()));
        return c;
    }
    for (std::size_t i = 0; i < expected.materials.size(); ++i)
        if (!same_material(expected.materials[i], got.materials[i], c, "material " + std::to_string(i))) return c;
    if (!got.material_patches.empty()) { c.note("material_patches " + std::to_string(got.material_patches.size())); }
    if (expected.level_distances.size() != got.level_distances.size()) { c.fail("level_distances count"); return c; }
    for (std::size_t i = 0; i < expected.level_distances.size(); ++i)
        if (!near(expected.level_distances[i], got.level_distances[i], 1e-5f)) {
            c.fail("level_distances " + std::to_string(i) + " " + std::to_string(expected.level_distances[i]) + " != " + std::to_string(got.level_distances[i]));
            return c;
        }
    if (expected.draws.size() != got.draws.size()) {
        c.fail("draws count " + std::to_string(expected.draws.size()) + " != " + std::to_string(got.draws.size()));
        return c;
    }
    for (std::size_t d = 0; d < expected.draws.size(); ++d) {
        const auto& a = expected.draws[d];
        const auto& b = got.draws[d];
        const auto w = "draw " + std::to_string(d);
        if (a.index_count != b.index_count) { c.fail(w + " index_count " + std::to_string(a.index_count) + " != " + std::to_string(b.index_count)); return c; }
        if (a.material != b.material) { c.fail(w + " material " + std::to_string(a.material) + " != " + std::to_string(b.material)); return c; }
        if (a.node != b.node) { c.fail(w + " node " + std::to_string(a.node) + " != " + std::to_string(b.node)); return c; }
        if (a.level != b.level) { c.fail(w + " level"); return c; }
        const auto aend = std::min<std::size_t>(std::size_t{a.first_index} + a.index_count, expected.indices.size());
        const auto bend = std::min<std::size_t>(std::size_t{b.first_index} + b.index_count, got.indices.size());
        if (aend - a.first_index != bend - b.first_index) { c.fail(w + " index range truncated"); return c; }
        const auto wa = world_of(expected, a.node);
        const auto wb = world_of(got, b.node);
        // Triangle attributes: order-preserving comparison; the importer
        // keeps the draw and its triangle order as exported.
        for (std::size_t k = 0; k + 2 < a.index_count; k += 3) {
            if (std::getenv("VERIFY_DRAW_DEBUG") && k == 0 && d == static_cast<std::size_t>(std::atoi(std::getenv("VERIFY_DRAW_DEBUG")))) {
                for (int corner = 0; corner < 3; ++corner) {
                    const auto ia = expected.indices[a.first_index + corner];
                    const auto ib = got.indices[b.first_index + corner];
                    float pa[3], pb[3];
                    world_point(wa, expected.vertices[ia].position, pa);
                    world_point(wb, got.vertices[ib].position, pb);
                    std::fprintf(stderr, "draw %zu corner %d exp pos %g %g %g uv %g %g | got pos %g %g %g uv %g %g\n", d, corner,
                                 pa[0], pa[1], pa[2], expected.vertices[ia].uv[0], expected.vertices[ia].uv[1],
                                 pb[0], pb[1], pb[2], got.vertices[ib].uv[0], got.vertices[ib].uv[1]);
                }
            }
            for (int corner = 0; corner < 3; ++corner) {
                const auto ia = expected.indices[a.first_index + k + corner];
                const auto ib = got.indices[b.first_index + k + corner];
                if (ia >= expected.vertices.size() || ib >= got.vertices.size()) { c.fail(w + " vertex index out of range"); return c; }
                if (!same_world_vertex(expected.vertices[ia], wa, got.vertices[ib], wb, c, w + " tri " + std::to_string(k / 3) + " corner " + std::to_string(corner))) return c;
            }
        }
    }
    std::vector<std::size_t> expected_anims, got_anims;
    for (std::size_t i = 0; i < expected.animations.size(); ++i)
        if (animation_moves(expected, i)) expected_anims.push_back(i);
    for (std::size_t i = 0; i < got.animations.size(); ++i)
        if (animation_moves(got, i)) got_anims.push_back(i);
    if (expected_anims.size() != got_anims.size()) {
        if (std::getenv("VERIFY_ANIM_DEBUG")) {
            const auto dump_all = [&](const char* tag, const assets::Model& model, const std::vector<std::size_t>& indices) {
                std::fprintf(stderr, "%s animations total %zu active %zu\n", tag, model.animations.size(), indices.size());
                for (const auto index : indices) {
                    const auto& anim = model.animations[index];
                    std::fprintf(stderr, " anim %zu frames %u rate %u nodes", index, anim.frame_count, anim.frame_rate);
                    for (const auto& n : anim.nodes) {
                        std::fprintf(stderr, " [node %d pos", n.matrix_index);
                        for (const auto& key : n.positions) std::fprintf(stderr, " (%u: %g %g %g)", key.frame, key.value[0], key.value[1], key.value[2]);
                        std::fprintf(stderr, " rot");
                        for (const auto& key : n.rotations) std::fprintf(stderr, " (%u: %g %g %g %g)", key.frame, key.value[0], key.value[1], key.value[2], key.value[3]);
                        if (n.matrix_index >= 0 && static_cast<std::size_t>(n.matrix_index) < model.nodes.size()) {
                            std::fprintf(stderr, " rest");
                            for (int k = 0; k < 12; ++k) std::fprintf(stderr, " %g", model.nodes[static_cast<std::size_t>(n.matrix_index)].values[k]);
                        }
                        std::fprintf(stderr, "]");
                    }
                    std::fprintf(stderr, "\n");
                }
            };
            dump_all("expected", expected, expected_anims);
            dump_all("got", got, got_anims);
        }
        c.fail("animations count " + std::to_string(expected_anims.size()) + " != " + std::to_string(got_anims.size()));
        return c;
    }
    for (std::size_t ai = 0; ai < expected_anims.size(); ++ai) {
        const auto ei = expected_anims[ai], gi = got_anims[ai];
        const auto& ea = expected.animations[ei];
        const auto& ga = got.animations[gi];
        const auto aw = "animation " + std::to_string(ai);
        if (ea.frame_rate != ga.frame_rate) { c.fail(aw + " frame_rate " + std::to_string(ea.frame_rate) + " != " + std::to_string(ga.frame_rate)); return c; }
        if (ea.frame_count != ga.frame_count) { c.fail(aw + " frame_count " + std::to_string(ea.frame_count) + " != " + std::to_string(ga.frame_count)); return c; }
        std::set<std::uint32_t> keys;
        for (const auto* anim : {&ea, &ga})
            for (const auto& node : anim->nodes) {
                if (node.matrix_index <= 0) continue;
                for (const auto& k : node.positions) keys.insert(k.frame);
                for (const auto& k : node.rotations) keys.insert(k.frame);
            }
        std::vector<float> samples;
        if (keys.empty()) samples.push_back(0.0f);
        else {
            samples.push_back(0.0f);
            std::uint32_t previous = 0;
            for (const auto frame : keys) {
                if (frame > previous) samples.push_back((static_cast<float>(previous) + static_cast<float>(frame)) * 0.5f);
                samples.push_back(static_cast<float>(frame));
                previous = frame;
            }
        }
        for (const auto frame : samples) {
            const auto pe = assets::animate_nodes(expected, ei, frame);
            const auto pg = assets::animate_nodes(got, gi, frame);
            for (std::size_t node = 0; node < expected.nodes.size(); ++node) {
                const auto wa = animated_world(expected, pe, static_cast<int>(node));
                const auto wb = animated_world(got, pg, static_cast<int>(node));
                for (int r = 0; r < 3; ++r)
                    for (int k = 0; k < 4; ++k) {
                        const float scale = std::max(1.0f, std::max(std::abs(wa.m[r][k]), std::abs(wb.m[r][k])));
                        if (std::abs(wa.m[r][k] - wb.m[r][k]) > 5e-3f * scale) {
                            if (std::getenv("VERIFY_ANIM_DEBUG")) {
                                const auto dump = [&](const char* tag, const assets::Model& model, const assets::Animation& anim,
                                                      const std::vector<formats::ShapeMatrix>& ours) {
                                    const auto local = model.nodes[node].values;
                                    std::fprintf(stderr, "%s node %zu name %s parent %d local", tag, node, model.nodes[node].name.c_str(),
                                                 model.parents[node]);
                                    for (int z = 0; z < 12; ++z) std::fprintf(stderr, " %g", local[z]);
                                    std::fprintf(stderr, " posed");
                                    for (int z = 0; z < 12; ++z) std::fprintf(stderr, " %g", ours[node].values[z]);
                                    std::fprintf(stderr, " anim_nodes");
                                    for (const auto& n : anim.nodes) {
                                        if (n.matrix_index != static_cast<std::int32_t>(node)) continue;
                                        std::fprintf(stderr, " [pos");
                                        for (const auto& key : n.positions) std::fprintf(stderr, " (%u: %g %g %g)", key.frame, key.value[0], key.value[1], key.value[2]);
                                        std::fprintf(stderr, " rot");
                                        for (const auto& key : n.rotations) std::fprintf(stderr, " (%u: %g %g %g %g)", key.frame, key.value[0], key.value[1], key.value[2], key.value[3]);
                                        std::fprintf(stderr, "]");
                                    }
                                    std::fprintf(stderr, "\n");
                                };
                                dump("expected", expected, ea, pe);
                                dump("got", got, ga, pg);
                            }
                            c.fail(aw + " node " + std::to_string(node) + " frame " + std::to_string(frame) + " matrix (" + std::to_string(r) + "," +
                                   std::to_string(k) + ") " + std::to_string(wa.m[r][k]) + " != " + std::to_string(wb.m[r][k]));
                            return c;
                        }
                    }
            }
        }
    }
    if (expected.wheels.size() != got.wheels.size()) { c.fail("wheels count " + std::to_string(expected.wheels.size()) + " != " + std::to_string(got.wheels.size())); return c; }
    for (std::size_t i = 0; i < expected.wheels.size(); ++i) {
        const auto& a = expected.wheels[i];
        const auto& b = got.wheels[i];
        if (!near(a.axle, b.axle, 1e-3f) || !near(a.low, b.low, 1e-3f) || !near(a.high, b.high, 1e-3f) || !near(a.tread, b.tread, 1e-3f)) {
            c.fail("wheels " + std::to_string(i)); return c;
        }
    }
    for (int k = 0; k < 3; ++k) {
        if (!near(expected.bounds_low[k], got.bounds_low[k], 5e-4f) || !near(expected.bounds_high[k], got.bounds_high[k], 5e-4f)) {
            c.fail("bounds " + std::to_string(k)); return c;
        }
    }
    return c;
}

struct Counts {
    std::size_t total = 0, ok = 0, skipped = 0, failed = 0;
};

struct Shard {
    std::size_t index = 0, count = 1;
};

bool in_shard(const Shard& shard, const fs::path& relative) {
    if (shard.count <= 1) return true;
    const auto text = path_text(relative);
    std::uint64_t h = 1469598103934665603ull;
    for (const unsigned char c : text) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h % shard.count == shard.index;
}

void walk_files(const fs::path& root, const std::string& ext, const std::function<void(const fs::path&)>& visit) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        if (lower_ext(it->path()) == ext) visit(it->path());
    }
}

bool verify_models(const fs::path& root, const fs::path& install, const fs::path& stage, const std::string& under, bool quiet, const Shard& shard, Counts& counts) {
    std::vector<fs::path> files;
    walk_files(under.empty() ? root : root / fs::path(std::u8string(under.begin(), under.end())), ".s", [&](const fs::path& p) { files.push_back(p); });
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        std::error_code ec;
        const auto rel = fs::relative(file, install, ec);
        if (!in_shard(shard, rel)) continue;
        if (fs::file_size(file, ec) == 0) { ++counts.skipped; continue; }
        ++counts.total;
        const auto staged_gltf = stage / rel.parent_path() / (file.stem().u8string() + u8".gltf");
        const auto staged_bin = stage / rel.parent_path() / (file.stem().u8string() + u8".bin");
        if (!fs::is_regular_file(staged_gltf, ec) || !fs::is_regular_file(staged_bin, ec)) {
            ++counts.failed;
            if (!quiet) std::cout << "MODEL MISSING\t" << path_text(rel) << "\n";
            continue;
        }
        const auto bytes = read_file(file);
        const auto body = formats::load_binary_shape_body(std::string_view(bytes));
        if (!body.ok()) {
            ++counts.failed;
            if (!quiet) std::cout << "MODEL ORIG\t" << path_text(rel) << "\t" << body.error << "\n";
            continue;
        }
        const auto shape = formats::parse_binary_shape_model(*body.body);
        if (!shape.ok()) {
            ++counts.failed;
            if (!quiet) std::cout << "MODEL ORIG\t" << path_text(rel) << "\t" << shape.error << "\n";
            continue;
        }
        const auto expected = assets::import_msts_shape(shape);
        const auto gltf_bytes = read_file(staged_gltf);
        const auto dir = staged_gltf.parent_path();
        const auto source_dir = file.parent_path();
        const auto resolve = [&](const std::string_view name) -> std::optional<fs::path> {
            if (name.empty()) return std::nullopt;
            std::error_code e;
            fs::path p = fs::path(std::u8string(name.begin(), name.end()));
            if (p.is_absolute()) return std::nullopt;
            auto candidate = (dir / p).lexically_normal();
            if (fs::is_regular_file(candidate, e)) return candidate;
            // An original image the glTF references (a texture KTX2 is never
            // in the source tree): its file in the source tree.
            candidate = (source_dir / p).lexically_normal();
            if (fs::is_regular_file(candidate, e)) return candidate;
            return std::nullopt;
        };
        assets::ModelImportOptions options;
        options.exists = [&](const std::string_view name) { return resolve(name).has_value(); };
        const auto imported = assets::import_gltf(gltf_bytes, file.stem().string() + ".gltf", [&](const std::string_view name) -> std::optional<std::string> {
            const auto found = resolve(name);
            if (!found) return std::nullopt;
            return read_file(*found);
        }, options);
        const auto cmp = compare_models(expected, imported.model);
        if (cmp.ok) {
            ++counts.ok;
        } else {
            ++counts.failed;
            if (!quiet) std::cout << "MODEL FAIL\t" << path_text(rel) << "\t" << cmp.why << "\n";
        }
    }
    return counts.failed == 0;
}

bool verify_sidecars(const fs::path& root, const fs::path& install, const fs::path& stage, const std::string& under, bool quiet, const Shard& shard, Counts& counts) {
    std::vector<fs::path> files;
    const auto scan = under.empty() ? root : root / fs::path(std::u8string(under.begin(), under.end()));
    for (const auto ext : {".sd", ".repaint"}) walk_files(scan, ext, [&](const fs::path& p) { files.push_back(p); });
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        std::error_code ec;
        const auto rel = fs::relative(file, install, ec);
        if (!in_shard(shard, rel)) continue;
        ++counts.total;
        const auto staged = stage / rel.parent_path() / (file.filename().u8string() + u8".json5");
        if (!fs::is_regular_file(staged, ec)) {
            ++counts.failed;
            if (!quiet) std::cout << "SIDECAR MISSING\t" << path_text(rel) << "\n";
            continue;
        }
        const auto text = read_file(file);
        const auto side_text = read_file(staged);
        if (fs::path(file).extension() == ".repaint" || fs::path(file).extension() == ".REPAINT") {
            auto orig = formats::parse_repaint(text);
            auto side = formats::parse_repaint_json5(side_text);
            if (!orig.ok() || !side.ok() || !side.value || formats::encode_repaint_json5(orig) != formats::encode_repaint_json5(*side.value)) {
                ++counts.failed;
                if (!quiet) std::cout << "SIDECAR FAIL\t" << path_text(rel) << "\t" << side.error << "\n";
            } else ++counts.ok;
            continue;
        }
        formats::SdJson5 orig;
        const auto decoded = decoded_text(text);
        if (auto shape = formats::parse_shape_description(decoded); shape.ok()) { orig.has_shape = true; orig.shape = *shape.value; }
        if (auto cab = formats::parse_cab_description(text); cab.ok()) { orig.has_cab = true; orig.cab = std::move(cab); }
        auto exterior = formats::parse_exterior_details(text);
        const bool exterior_any = !exterior.interior_parts.empty() || !exterior.animations.empty() || !exterior.doors.empty()
            || !exterior.wagon_objects.empty() || !exterior.ladders.empty() || !exterior.planes.empty() || !exterior.ledges.empty();
        if (exterior_any) { orig.has_exterior = true; orig.exterior = std::move(exterior); }
        auto side = formats::parse_sd_json5(side_text);
        if (!side.ok() || (!orig.has_shape && !orig.has_cab && !orig.has_exterior)
            || formats::encode_sd_json5(orig) != formats::encode_sd_json5(side)) {
            ++counts.failed;
            if (!quiet) std::cout << "SIDECAR FAIL\t" << path_text(rel) << "\t" << side.error << "\n";
        } else ++counts.ok;
    }
    return counts.failed == 0;
}

bool verify_textures(const fs::path& stage, const std::string& under, bool quiet, const Shard& shard, Counts& counts) {
    const auto scan = under.empty() ? stage : stage / fs::path(std::u8string(under.begin(), under.end()));
    std::vector<fs::path> files;
    walk_files(scan, ".ktx2", [&](const fs::path& p) { files.push_back(p); });
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        if (!in_shard(shard, fs::relative(file, stage))) continue;
        ++counts.total;
        const auto bytes = read_file(file);
        const auto decoded = formats::decode_ktx2(bytes);
        if (!decoded.ok()) {
            ++counts.failed;
            if (!quiet) std::cout << "KTX2 FAIL\t" << path_text(fs::relative(file, stage)) << "\t" << decoded.error << "\n";
            continue;
        }
        // A complete mip chain and RGBA pixels of the declared base size.
        const auto& img = *decoded.image;
        std::size_t expected = 0;
        for (auto side = std::max(img.width, img.height); side > 0; side >>= 1) ++expected;
        const std::size_t actual = 1 + img.mips.size();
        if (actual != expected || img.pixels.size() != std::size_t{img.width} * img.height * 4) {
            ++counts.failed;
            if (!quiet) std::cout << "KTX2 MIPS\t" << path_text(fs::relative(file, stage)) << "\t" << actual << "/" << expected << "\n";
        } else ++counts.ok;
    }
    return counts.failed == 0;
}

} // namespace

int main(int argc, char** argv) {
    auto args = core::utf8_arguments(argc, argv);
    if (!args.empty()) args.erase(args.begin());
    if (args.size() < 2) {
        std::cerr << "usage: openrts-content-verify <install-root> <stage-root> [--under <subdir>] [--models] [--sidecars] [--textures] [--quiet]\n";
        return 2;
    }
    const auto from_u8 = [](const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); };
    const fs::path install = fs::absolute(from_u8(args[0]));
    const fs::path stage = fs::absolute(from_u8(args[1]));
    std::string under;
    bool models = false, sidecars = false, textures = false, quiet = false;
    Shard shard;
    for (std::size_t i = 2; i < args.size(); ++i) {
        const auto& a = args[i];
        if (a == "--models") models = true;
        else if (a == "--sidecars") sidecars = true;
        else if (a == "--textures") textures = true;
        else if (a == "--quiet") quiet = true;
        else if (a == "--under" && i + 1 < args.size()) under = args[++i];
        else if (a == "--shard" && i + 2 < args.size()) {
            shard.index = static_cast<std::size_t>(std::strtoull(args[++i].c_str(), nullptr, 10));
            shard.count = static_cast<std::size_t>(std::strtoull(args[++i].c_str(), nullptr, 10));
            if (shard.count == 0 || shard.index >= shard.count) { std::cerr << "bad --shard\n"; return 2; }
        }
        else { std::cerr << "unknown option " << a << "\n"; return 2; }
    }
    if (!models && !sidecars && !textures) models = sidecars = textures = true;
    const fs::path scan = under.empty() ? install : install / from_u8(under);
    if (!fs::is_directory(scan)) { std::cerr << "no folder " << scan.string() << "\n"; return 2; }
    bool all = true;
    if (models) {
        Counts c;
        const bool ok = verify_models(install, install, stage, under, quiet, shard, c);
        std::cout << "models: " << c.ok << "/" << c.total << " ok, " << c.failed << " failed, " << c.skipped << " empty skipped\n";
        all = all && ok;
    }
    if (sidecars) {
        Counts c;
        const bool ok = verify_sidecars(install, install, stage, under, quiet, shard, c);
        std::cout << "sidecars: " << c.ok << "/" << c.total << " ok, " << c.failed << " failed\n";
        all = all && ok;
    }
    if (textures) {
        Counts c;
        const bool ok = verify_textures(stage, under, quiet, shard, c);
        std::cout << "textures: " << c.ok << "/" << c.total << " ok, " << c.failed << " failed\n";
        all = all && ok;
    }
    return all ? 0 : 1;
}
